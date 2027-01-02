#!/usr/bin/env python3
"""Pack a linked RV32 application and its JSON manifest into a .cart file.

Standard library only. Identical input gives an identical file. Everything the
VM could not run, or would run differently from a native build, is an error, and
nothing is written on error.
"""
import argparse
import hashlib
import pathlib
import re
import struct
import sys
import zlib

import cart_manifest_gen as manifest

RO_BASE, RW_BASE = 0x10000000, 0x20000000
SEGMENT_MAX = 0x10000000
EVENT_BYTES = 96
HEADER = struct.Struct("<4sHHIIIIIHH16s12sI")
SECTION = struct.Struct("<HHIII")
MANIFEST_MAX = 4096
ISA_RVC = 1
S_MANIFEST, S_RO, S_DATA, S_ICON = 1, 2, 3, 4
T_ID, T_NAME, T_VERSION, T_ABI, T_MIN, T_PREF, T_REQ, T_OPT = range(1, 9)
T_SCENE = 0x8009  # a host that does not know it runs the application all the same

# zicsr and zifencei come from the flags libgcc is built with. If an application
# does use such an instruction, the VM stops it there.
EXTENSIONS = {"i", "m", "c", "zca", "zmmul", "zicsr", "zifencei"}
CODE = {".text", ".rodata"}
WRITABLE = {".data", ".bss"}


class PackError(Exception):
    pass


class Elf:
    """The little of a 32-bit little-endian RISC-V executable that matters here."""

    def __init__(self, raw):
        self.raw = raw
        if raw[:4] != b"\x7fELF" or raw[4:7] != b"\x01\x01\x01":
            raise PackError("not a 32-bit little-endian ELF file")
        (kind, machine, _, self.entry, phoff, shoff, self.flags, _, phsize, phnum, shsize, shnum,
         names) = struct.unpack_from("<HHIIIIIHHHHHH", raw, 16)
        if kind != 2 or machine != 243:
            raise PackError("not a linked RISC-V executable")
        self.segments = [dict(zip(
            ("type", "offset", "vaddr", "paddr", "filesz", "memsz", "flags", "align"),
            struct.unpack_from("<8I", raw, phoff + i * phsize))) for i in range(phnum)]
        self.sections = [dict(zip(
            ("name", "type", "flags", "addr", "offset", "size", "link", "info", "align", "entsize"),
            struct.unpack_from("<10I", raw, shoff + i * shsize))) for i in range(shnum)]
        strings = self.sections[names]
        for s in self.sections:
            s["name"] = self.string(strings, s["name"])
        self.symbols = [
            (name, value, shndx)
            for table in self.sections if table["type"] == 2
            for name, value, shndx in self.read_symbols(table)
        ]

    def string(self, table, at):
        start = table["offset"] + at
        return self.raw[start:self.raw.index(b"\0", start)].decode("utf-8")

    def read_symbols(self, table):
        for at in range(table["offset"], table["offset"] + table["size"], 16):
            name, value, _, _, _, shndx = struct.unpack_from("<IIIBBH", self.raw, at)
            yield self.string(self.sections[table["link"]], name), value, shndx

    def section(self, name):
        return next((s for s in self.sections if s["name"] == name), None)

    def body(self, section):
        if section is None or section["type"] == 8:
            return b""
        return self.raw[section["offset"]:section["offset"] + section["size"]]

    def symbol(self, name):
        found = [v for n, v, shndx in self.symbols if n == name and shndx != 0]
        if not found:
            raise PackError(f"symbol {name!r} is not defined")
        return found[0]


def uleb(raw, at):
    value = shift = 0
    while True:
        byte = raw[at]
        at += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if byte < 0x80:
            return value, at


def architecture(raw):
    """The arch string in .riscv.attributes, such as rv32i2p1_m2p0_c2p0."""
    if raw[:1] != b"A":
        raise PackError("no .riscv.attributes, so the instruction set is unknown")
    at = raw.index(b"\0", 5) + 1  # skip the length and the vendor name
    at += 5                       # file scope tag and its length
    while at < len(raw):
        tag, at = uleb(raw, at)
        if tag % 2:  # odd tags hold text, even ones numbers
            end = raw.index(b"\0", at)
            if tag == 5:
                return raw[at:end].decode("ascii")
            at = end + 1
        else:
            _, at = uleb(raw, at)
    raise PackError("no instruction set in .riscv.attributes")


def check_architecture(arch):
    if not arch.startswith("rv32"):
        raise PackError(f"built for {arch}, expected rv32")
    used = [re.sub(r"\d+p\d+$", "", part) for part in arch[4:].split("_")]
    extra = sorted(set(used) - EXTENSIONS)
    if extra:
        raise PackError(f"instruction set extension {extra[0]!r} is not supported ({arch})")


def check_elf(elf, allow_data):
    if elf.flags & 0x6:
        raise PackError("built for a floating-point ABI, use -mabi=ilp32")
    if elf.flags & 0x8:
        raise PackError("built for RV32E")
    check_architecture(architecture(elf.body(elf.section(".riscv.attributes"))))
    for name, _, shndx in elf.symbols:
        if name and shndx == 0:
            raise PackError(f"undefined symbol {name!r}")
        if name == "__global_pointer$" and shndx != 0:
            raise PackError("__global_pointer$ is defined, but gp is 0 in an application")
    for seg in elf.segments:
        if seg["type"] == 1 and seg["flags"] & 3 == 3:
            raise PackError("a segment is both writable and executable")
    for s in elf.sections:
        if not s["flags"] & 2 or not s["size"]:  # takes no memory at run time
            continue
        if s["name"] == ".init_array":
            raise PackError("constructors and destructors do not run")
        if s["name"] not in CODE | WRITABLE:
            raise PackError(f"unexpected section {s['name']!r}, link with sdk/cart/cart.ld")
        if s["name"] in CODE and s["flags"] & 1:
            raise PackError(f"{s['name']} is writable")
        if s["name"] in WRITABLE and not allow_data:
            raise PackError(f"{s['name']} holds {s['size']} bytes. Writable globals outlive a native "
                            "relaunch but not this one: keep them in the state, or allow them")


def read_only(elf):
    """Everything mapped at RO_BASE, gaps between sections included."""
    parts = [s for s in map(elf.section, sorted(CODE)) if s and s["size"]]
    if not parts or min(s["addr"] for s in parts) != RO_BASE:
        raise PackError(f"code does not start at {RO_BASE:#x}")
    size = max(s["addr"] + s["size"] for s in parts) - RO_BASE
    if size > SEGMENT_MAX:
        raise PackError(f"{size} bytes of code and constants, at most {SEGMENT_MAX}")
    out = bytearray(size)
    for s in parts:
        out[s["addr"] - RO_BASE:s["addr"] - RO_BASE + s["size"]] = elf.body(s)
    return bytes(out)


def layout(elf, ro, entry_symbol, declared):
    """Returns (stack bytes, .data contents, ram bytes)."""
    stack = elf.symbol("__cart_stack_bytes")
    if not 0 < stack <= SEGMENT_MAX or stack % 16:
        raise PackError(f"stack of {stack} bytes, expected a positive multiple of 16")
    end = RW_BASE + stack + EVENT_BYTES
    data = b""
    for name in (".data", ".bss"):
        s = elf.section(name)
        if s is None or not s["size"]:
            continue
        start = end + -end % max(s["align"], 1)
        if s["addr"] != start:
            raise PackError(f"{name} is at {s['addr']:#x}, expected {start:#x}")
        if name == ".data":
            data = bytes(start - end) + elf.body(s)
        end = start + s["size"]
    state = elf.symbol("__cart_state")
    if state != end + -end % 16:
        raise PackError(f"state is at {state:#x}, expected {end + -end % 16:#x}")

    at = elf.symbol(entry_symbol) - RO_BASE
    if at % 4 or not 0 <= at <= len(ro) - 8:
        raise PackError(f"{entry_symbol} is not a constant")
    state_bytes, on_event = struct.unpack_from("<II", ro, at)
    if on_event % 2 or not 0 <= on_event - RO_BASE < len(ro):
        raise PackError(f"{entry_symbol}.on_event is not a function")
    needed = state - RW_BASE + state_bytes
    if declared and declared < needed:
        raise PackError(f"ram_bytes is {declared}, but stack ({stack}), event, data and state "
                        f"({state_bytes}) take {needed}")
    ram = max(declared, needed)
    if ram > SEGMENT_MAX:
        raise PackError(f"{ram} bytes of RAM, at most {SEGMENT_MAX}")
    return stack, data, ram


def padded(raw):
    return raw + bytes(-len(raw) % 4)


def encode_manifest(m):
    def field(tag, value):
        return struct.pack("<HH", tag, len(value)) + padded(value)

    out = field(T_ID, m["id"].encode()) + field(T_NAME, m["name"].encode())
    if m["version"]:
        out += field(T_VERSION, m["version"].encode())
    out += field(T_ABI, struct.pack("<H", m["abi"]))
    for tag, key in ((T_MIN, "min"), (T_PREF, "pref")):
        if m[key]:
            out += field(tag, struct.pack("<I", m[key]))
    for tag, key in ((T_REQ, "requires"), (T_OPT, "optional")):
        for name, major in m[key]:
            out += field(tag, struct.pack("<H", major) + name.encode())
    for ident, name, actions in m["scenes"]:
        value = ident.encode() + b"\0" + name.encode() + b"\0"
        out += field(T_SCENE, value + b"".join(bytes((n,)) + t.encode() + b"\0" for n, t in actions))
    return out


def pack(elf_bytes, json_text, entry_symbol, allow_data=False, icon=None):
    m = manifest.parse(json_text, "rv32im", 0)
    try:
        elf = Elf(elf_bytes)
        check_elf(elf, allow_data)
        ro = read_only(elf)
        stack, data, ram = layout(elf, ro, entry_symbol, m["ram"])
    except (struct.error, IndexError, ValueError) as exc:
        raise PackError(f"damaged ELF file: {exc}") from None
    rvc = bool(elf.flags & 1)
    if elf.entry % (2 if rvc else 4) or not 0 <= elf.entry - RO_BASE < len(ro):
        raise PackError(f"entry point {elf.entry:#x} is outside the code")

    sections = [(S_MANIFEST, encode_manifest(m)), (S_RO, ro)]
    if data:
        sections.append((S_DATA, data))
    if icon:
        sections.append((S_ICON, icon))
    assert len(sections[0][1]) <= MANIFEST_MAX
    table = body = b""
    start = HEADER.size + len(sections) * SECTION.size
    for kind, content in sections:
        body = padded(body)
        table += SECTION.pack(kind, 0, start + len(body), len(content), zlib.crc32(content))
        body += content

    def header(build_id):
        fields = (b"CART", 1, HEADER.size, ISA_RVC if rvc else 0, start + len(body), elf.entry, ram,
                  stack, len(sections), 0, build_id, bytes(12))
        plain = HEADER.pack(*fields, 0)
        return HEADER.pack(*fields, zlib.crc32(table, zlib.crc32(plain[:-4])))

    build_id = hashlib.sha256(header(bytes(16)) + table + body).digest()[:16]
    return header(build_id) + table + body


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("elf", type=pathlib.Path)
    ap.add_argument("--manifest", required=True, type=pathlib.Path)
    ap.add_argument("--entry", required=True, help="name of the cart_app_entry_t")
    ap.add_argument("--allow-data", action="store_true", help="accept writable globals")
    ap.add_argument("-o", "--output", required=True, type=pathlib.Path)
    args = ap.parse_args(argv)
    try:
        json_text = args.manifest.read_bytes().decode("utf-8")
        icon = manifest.read_icon(manifest.parse(json_text, "rv32im", 0), args.manifest)
        cart = pack(args.elf.read_bytes(), json_text, args.entry, args.allow_data, icon)
        args.output.write_bytes(cart)
    except manifest.ManifestError as exc:
        print(f"{args.manifest}: {exc}", file=sys.stderr)
        return 1
    except (OSError, UnicodeDecodeError, PackError) as exc:
        print(f"{args.elf}: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
