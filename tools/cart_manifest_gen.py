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
import sys

U16 = 0xFFFF
U32 = 0xFFFFFFFF
APP_ID_MAX = 32    # CART_APP_ID_MAX, including NUL
APP_NAME_MAX = 48  # CART_APP_NAME_MAX, including NUL
SVC_NAME_MAX = 24  # CART_SVC_NAME_MAX, including NUL
MAX_DEPS = 16      # CART_MANIFEST_MAX_REQ / _OPT
ARCHES = {"native": "CART_ARCH_NATIVE", "rv32im": "CART_ARCH_RV32IM"}


class ManifestError(Exception):
    pass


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


def parse(source, arch, image_bytes):
    try:
        root = json.loads(source, object_pairs_hook=unique_object, parse_constant=no_constant)
    except ValueError as exc:
        raise ManifestError(f"invalid JSON: {exc}") from None
    if not isinstance(root, dict):
        raise ManifestError("expected a JSON object")
    known = {"id", "name", "version", "runtime", "resources", "requires", "optional"}
    unknown = sorted(set(root) - known)
    if unknown:
        raise ManifestError(f"unknown field {unknown[0]!r}")

    m = {
        "id": text(root.get("id"), "id", APP_ID_MAX, r"[A-Za-z0-9][A-Za-z0-9._-]*"),
        "name": text(root.get("name"), "name", APP_NAME_MAX),
    }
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


def emit(m, symbol, header_name, origin):
    guard = f"{symbol.upper()}_MANIFEST_H"
    note = f"/* Generated from {origin} by cart_manifest_gen.py. Do not edit. */\n"
    header = (
        f"{note}#ifndef {guard}\n#define {guard}\n\n#include \"cart_host.h\"\n\n"
        f"extern const cart_manifest_t {symbol}_manifest;\n"
        f"extern const char {symbol}_name[];\n\n#endif\n"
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
    )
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
    except (OSError, UnicodeDecodeError, ManifestError) as exc:
        print(f"{args.manifest}: {exc}", file=sys.stderr)
        return 1
    header_name = f"{args.symbol}_manifest.h"
    header, source = emit(m, args.symbol, header_name, args.manifest.name)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    (args.out_dir / header_name).write_text(header, encoding="utf-8")
    (args.out_dir / f"{args.symbol}_manifest.c").write_text(source, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
