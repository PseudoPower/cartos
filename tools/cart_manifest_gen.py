#!/usr/bin/env python3
"""Turn a JSON application manifest into C source. Standard library only.

Missing resource fields become 0. Anything ambiguous is an error: unknown or
repeated keys, numbers that are not plain integers, values out of range, and
declarations that contradict each other. Nothing is written on error.

The JSON describes the application, not one build of it. The architecture and
the copied image size differ per build, so the build passes them as options.
"""
import argparse
import json
import pathlib
import re
import struct
import sys
import zlib

U16 = 0xFFFF
U32 = 0xFFFFFFFF
APP_ID_MAX = 32    # CART_APP_ID_MAX, including NUL
APP_NAME_MAX = 48  # CART_APP_NAME_MAX, including NUL
SVC_NAME_MAX = 24  # CART_SVC_NAME_MAX, including NUL
MAX_DEPS = 16      # CART_MANIFEST_MAX_REQ / _OPT
ICON_SIDE = 96     # CART_ICON_SIDE
SCENE_ID_MAX = 16    # CART_SCENE_ID_MAX, including NUL
SCENE_NAME_MAX = 24  # CART_SCENE_NAME_MAX, including NUL
SCENE_ACTIONS = 8    # CART_SCENE_ACTIONS
APP_SCENES = 4       # CART_APP_SCENES
ACTIONS = (64, 127)  # CART_ACTION_SCENE_FIRST, _LAST
ARCHES = {"native": "CART_ARCH_NATIVE", "rv32im": "CART_ARCH_RV32IM"}


class ManifestError(Exception):
    pass


def png_rows(raw, channels, stride):
    """Undoes the filters of PNG, one row after the other."""
    before = bytearray(stride)
    for at in range(0, len(raw), stride + 1):
        kind, row = raw[at], bytearray(raw[at + 1:at + 1 + stride])
        for i in range(stride):
            a = row[i - channels] if i >= channels else 0
            b, c = before[i], before[i - channels] if i >= channels else 0
            p = a + b - c
            paeth = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            row[i] = (row[i] + (0, a, b, (a + b) // 2, paeth)[kind]) & 255
        before = row
        yield row


def icon(raw, where):
    """A PNG of 96 x 96 pixels as 16 greys, two pixels to a byte. What is
    transparent turns white."""
    try:
        if raw[:8] != b"\x89PNG\r\n\x1a\n":
            raise ManifestError(f"{where}: not a PNG file")
        at, data, head = 8, b"", None
        while at < len(raw):
            size, kind = struct.unpack_from(">I4s", raw, at)
            body = raw[at + 8:at + 8 + size]
            if kind == b"IHDR":
                head = struct.unpack(">IIBBBBB", body)
            elif kind == b"IDAT":
                data += body
            at += 12 + size
        width, height, depth, colour, _, _, interlaced = head
        if (width, height) != (ICON_SIDE, ICON_SIDE):
            raise ManifestError(f"{where}: {width} x {height} pixels, expected {ICON_SIDE} x {ICON_SIDE}")
        channels = {0: 1, 2: 3, 4: 2, 6: 4}.get(colour)
        if depth != 8 or channels is None or interlaced:
            raise ManifestError(f"{where}: save it with 8 bits per channel, without a palette or interlacing")
        rows = list(png_rows(zlib.decompress(data), channels, width * channels))
        out = bytearray()
        for row in rows:
            greys = []
            for x in range(0, len(row), channels):
                p = row[x:x + channels]
                grey = p[0] if channels < 3 else (p[0] * 77 + p[1] * 150 + p[2] * 29 + 128) >> 8
                alpha = p[-1] if channels in (2, 4) else 255
                greys.append(((grey * alpha + 255 * (255 - alpha)) // 255 * 15 + 127) // 255)
            out += bytes(a << 4 | b for a, b in zip(greys[::2], greys[1::2]))
        if len(out) != ICON_SIDE * ICON_SIDE // 2:
            raise ValueError("too few rows")
        return bytes(out)
    except (struct.error, IndexError, TypeError, ValueError, zlib.error) as exc:
        raise ManifestError(f"{where}: damaged PNG file: {exc}") from None


def read_icon(m, manifest_path):
    """The icon named in the manifest, which lies beside it. None without one."""
    return icon((manifest_path.parent / m["icon"]).read_bytes(), m["icon"]) if m["icon"] else None


def unique_object(pairs):
    out = {}
    for key, value in pairs:
        if key in out:
            raise ManifestError(f"repeated key {key!r}")
        out[key] = value
    return out


def no_constant(text):
    raise ManifestError(f"{text} is not a number")


def section(obj, key, allowed, required):
    if key not in obj and not required:
        return {}
    value = obj.get(key)
    if not isinstance(value, dict):
        raise ManifestError(f"{key}: expected an object")
    if allowed is not None:
        unknown = sorted(set(value) - set(allowed))
        if unknown:
            raise ManifestError(f"{key}: unknown field {unknown[0]!r}")
    return value


def integer(obj, key, where, low, high, default=None):
    if key not in obj:
        if default is None:
            raise ManifestError(f"{where}{key}: missing")
        return default
    value = obj[key]
    # bool is an int in Python; 1.0 and 1e3 arrive as float.
    if type(value) is not int:
        raise ManifestError(f"{where}{key}: expected an integer, got {json.dumps(value)}")
    if not low <= value <= high:
        raise ManifestError(f"{where}{key}: {value} is outside {low}..{high}")
    return value


def text(value, where, limit, pattern=None):
    if not isinstance(value, str) or not value:
        raise ManifestError(f"{where}: expected non-empty text")
    try:
        raw = value.encode("utf-8")
    except UnicodeEncodeError:
        raise ManifestError(f"{where}: not valid Unicode text") from None
    if len(raw) >= limit:
        raise ManifestError(f"{where}: {len(raw)} bytes, at most {limit - 1}")
    if any(b < 0x20 or b == 0x7F for b in raw):
        raise ManifestError(f"{where}: control characters are not allowed")
    if pattern and not re.fullmatch(pattern, value):
        raise ManifestError(
            f"{where}: {value!r} may use only letters, digits, '.', '_' and '-', "
            "starting with a letter or digit"
        )
    return value


def dependencies(root, key):
    deps = section(root, key, None, False)
    if len(deps) > MAX_DEPS:
        raise ManifestError(f"{key}: {len(deps)} services, at most {MAX_DEPS}")
    out = []
    for name in deps:
        text(name, f"{key}: service name", SVC_NAME_MAX, r"[A-Za-z0-9][A-Za-z0-9._-]*")
        out.append((name, integer(deps, name, f"{key}.", 1, U16)))
    return out


def entries(obj, key, where, limit, allowed):
    """A list of objects, each with no other fields than those allowed."""
    value = obj.get(key, [])
    if not isinstance(value, list):
        raise ManifestError(f"{where}{key}: expected a list")
    if len(value) > limit:
        raise ManifestError(f"{where}{key}: {len(value)} entries, at most {limit}")
    for i, entry in enumerate(value):
        if not isinstance(entry, dict):
            raise ManifestError(f"{where}{key}[{i}]: expected an object")
        unknown = sorted(set(entry) - set(allowed))
        if unknown:
            raise ManifestError(f"{where}{key}[{i}]: unknown field {unknown[0]!r}")
    return value


def scenes(root):
    """Situations in which the keys may do something else, and what only they can do."""
    out = []
    for i, s in enumerate(entries(root, "scenes", "", APP_SCENES, ("id", "name", "actions"))):
        where = f"scenes[{i}]."
        ident = text(s.get("id"), f"{where}id", SCENE_ID_MAX, r"[A-Za-z0-9][A-Za-z0-9._-]*")
        if ident in (o[0] for o in out):
            raise ManifestError(f"{where}id: {ident!r} is there twice")
        acts = []
        for k, a in enumerate(entries(s, "actions", where, SCENE_ACTIONS, ("id", "name"))):
            at = f"{where}actions[{k}]."
            number = integer(a, "id", at, *ACTIONS)
            if number in (n for n, _ in acts):
                raise ManifestError(f"{at}id: {number} is there twice")
            acts.append((number, text(a.get("name"), f"{at}name", SCENE_NAME_MAX)))
        out.append((ident, text(s.get("name"), f"{where}name", SCENE_NAME_MAX), acts))
    return out


def parse(source, arch, image_bytes):
    try:
        root = json.loads(source, object_pairs_hook=unique_object, parse_constant=no_constant)
    except ValueError as exc:
        raise ManifestError(f"invalid JSON: {exc}") from None
    if not isinstance(root, dict):
        raise ManifestError("expected a JSON object")
    known = {"id", "name", "icon", "version", "runtime", "resources", "requires", "optional", "scenes"}
    unknown = sorted(set(root) - known)
    if unknown:
        raise ManifestError(f"unknown field {unknown[0]!r}")

    m = {
        "id": text(root.get("id"), "id", APP_ID_MAX, r"[A-Za-z0-9][A-Za-z0-9._-]*"),
        "name": text(root.get("name"), "name", APP_NAME_MAX),
    }
    m["icon"] = text(root["icon"], "icon", 64, r"[A-Za-z0-9][A-Za-z0-9._-]*") if "icon" in root else ""
    m["version"] = text(root["version"], "version", 64) if "version" in root else ""

    runtime = section(root, "runtime", ("abi", "ram_bytes"), True)
    m["abi"] = integer(runtime, "abi", "runtime.", 1, U16)
    m["arch"] = ARCHES[arch]
    m["ram"] = integer(runtime, "ram_bytes", "runtime.", 0, U32, 0)
    m["image"] = image_bytes

    low, high = "host_memory_min_bytes", "host_memory_preferred_bytes"
    resources = section(root, "resources", (low, high), False)
    m["min"] = integer(resources, low, "resources.", 0, U32, 0)
    m["pref"] = integer(resources, high, "resources.", 0, U32, 0)
    if m["pref"] and m["pref"] < m["min"]:
        raise ManifestError(f"resources: {high} {m['pref']} is below {low} {m['min']}")

    m["requires"] = dependencies(root, "requires")
    m["optional"] = dependencies(root, "optional")
    both = sorted({n for n, _ in m["requires"]} & {n for n, _ in m["optional"]})
    if both:
        raise ManifestError(f"{both[0]!r} is both required and optional")
    m["scenes"] = scenes(root)
    return m


def c_string(value):
    out = ""
    for b in value.encode("utf-8"):
        plain = 0x20 <= b < 0x7F and chr(b) not in '"\\?'
        out += chr(b) if plain else f"\\{b:03o}"
    return f'"{out}"'


def c_deps(field, deps):
    if not deps:
        return ""
    rows = "".join(f"        {{{c_string(n)}, {v}u}},\n" for n, v in deps)
    return f"    .{field} = {{\n{rows}    }},\n"


def c_bytes(symbol, data):
    rows = "".join("    " + " ".join(f"{b}," for b in data[i:i + 24]) + "\n" for i in range(0, len(data), 24))
    return f"\nconst uint8_t {symbol}_icon[{len(data)}] = {{\n{rows}}};\n"


def c_scenes(symbol, scenes):
    rows = ""
    for ident, name, acts in scenes:
        rows += f"    {{{c_string(ident)}, {c_string(name)}, {len(acts)}u, {{\n"
        rows += "".join(f"        {{{n}u, {c_string(t)}}},\n" for n, t in acts) or "        {0u, {0}}\n"
        rows += "    }},\n"
    return (f"\nstatic const cart_scene_t scenes[] = {{\n{rows}}};\n"
            f"const cart_scene_list_t {symbol}_scenes = {{scenes, {len(scenes)}u}};\n")


def emit(m, symbol, header_name, origin, pixels=None):
    guard = f"{symbol.upper()}_MANIFEST_H"
    note = f"/* Generated from {origin} by cart_manifest_gen.py. Do not edit. */\n"
    header = (
        f"{note}#ifndef {guard}\n#define {guard}\n\n#include \"cart_host.h\"\n"
        + ("#include \"cart_scene.h\"\n" if m["scenes"] else "") + "\n"
        f"extern const cart_manifest_t {symbol}_manifest;\n"
        f"extern const char {symbol}_name[];\n"
        + (f"extern const uint8_t {symbol}_icon[{len(pixels)}]; /* as in cart_icon.h */\n" if pixels else "")
        + (f"extern const cart_scene_list_t {symbol}_scenes;\n" if m["scenes"] else "")
        + "\n#endif\n"
    )
    source = (
        f"{note}#include \"{header_name}\"\n\n"
        f"const char {symbol}_name[] = {c_string(m['name'])};\n\n"
        f"const cart_manifest_t {symbol}_manifest = {{\n"
        f"    .id = {c_string(m['id'])},\n"
        f"    .abi_ver = {m['abi']}u,\n"
        f"    .arch = {m['arch']},\n"
        f"    .ram_bytes = {m['ram']}u,\n"
        f"    .image_bytes = {m['image']}u,\n"
        f"    .req_count = {len(m['requires'])}u,\n"
        f"    .opt_count = {len(m['optional'])}u,\n"
        f"{c_deps('requires_svc', m['requires'])}"
        f"{c_deps('optional_svc', m['optional'])}"
        f"    .resources = {{\n"
        f"        .host_memory_min_bytes = {m['min']}u,\n"
        f"        .host_memory_preferred_bytes = {m['pref']}u\n    }}\n}};\n"
    ) + (c_scenes(symbol, m["scenes"]) if m["scenes"] else "") + (c_bytes(symbol, pixels) if pixels else "")
    return header, source


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("manifest", type=pathlib.Path)
    ap.add_argument("--symbol", required=True, help="C identifier prefix")
    ap.add_argument("--out-dir", required=True, type=pathlib.Path)
    ap.add_argument("--arch", required=True, choices=ARCHES, help="target of this build")
    ap.add_argument("--image-bytes", type=int, default=0,
                    help="RAM taken by copied code and constants, 0 when run in place")
    args = ap.parse_args(argv)
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", args.symbol):
        ap.error("--symbol must be a C identifier starting with a letter")
    if not 0 <= args.image_bytes <= U32:
        ap.error(f"--image-bytes must be within 0..{U32}")
    if args.arch == "native" and args.image_bytes != 0:
        ap.error("--image-bytes must be 0 for native")
    try:
        m = parse(args.manifest.read_bytes().decode("utf-8"), args.arch, args.image_bytes)
        pixels = read_icon(m, args.manifest)
    except (OSError, UnicodeDecodeError, ManifestError) as exc:
        print(f"{args.manifest}: {exc}", file=sys.stderr)
        return 1
    header_name = f"{args.symbol}_manifest.h"
    header, source = emit(m, args.symbol, header_name, args.manifest.name, pixels)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    (args.out_dir / header_name).write_text(header, encoding="utf-8")
    (args.out_dir / f"{args.symbol}_manifest.c").write_text(source, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
