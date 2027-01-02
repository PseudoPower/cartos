#!/usr/bin/env python3
"""tools/cart_pack.py against hand-made ELF files: what it writes, what it refuses."""
import json
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import cart_manifest_gen  # noqa: E402
import cart_pack  # noqa: E402

RO, RW, STACK = 0x10000000, 0x20000000, 1024
ARCH = "rv32i2p1_m2p0_c2p0_zicsr2p0_zifencei2p0_zmmul1p0_zca1p0"
MANIFEST = {"id": "app", "name": "应用", "version": "1.2", "runtime": {"abi": 1},
            "resources": {"host_memory_min_bytes": 10},
            "requires": {"ui.tree": 1, "kv": 258}, "optional": {"audio": 1}}
W, A, X = 1, 2, 4


def attributes(arch):
    body = b"\x04\x10" + b"\x05" + arch.encode() + b"\0"
    body = b"\x01" + struct.pack("<I", len(body) + 5) + body
    return b"A" + struct.pack("<I", len(body) + 10) + b"riscv\0" + body


def elf(text=b"\x13\0\0\0" * 4, state_bytes=100, on_event=RO, data=b"", bss=0, arch=ARCH, flags=1,
        stack=STACK, extra_sections=(), extra_symbols=(), segments=None, drop=(), data_at=None,
        bss_at=None, state=None, entry=RO, entry_struct=None, kind=2, machine=243, text_flags=A | X):
    """One .text with the entry descriptor in .rodata right behind it."""
    rodata_at = RO + len(text)
    rodata = struct.pack("<II", state_bytes, on_event)
    data_at = RW + stack + 96 if data_at is None else data_at
    bss_at = (data_at + len(data) + 3) // 4 * 4 if bss_at is None else bss_at
    end = bss_at + bss if bss else data_at + len(data)
    symbols = [("", 0, 0), ("_start", RO, 1), ("app_x", entry_struct or rodata_at, 2), ("__cart_stack_bytes", stack, 0xFFF1),
               ("__cart_state", (end + 15) // 16 * 16 if state is None else state, 0xFFF1), *extra_symbols]
    symbols = [s for s in symbols if s[0] not in drop]
    strings, table = b"\0", b""
    for name, value, shndx in symbols:
        table += struct.pack("<IIIBBH", len(strings) if name else 0, value, 0, 0, 0, shndx)
        strings += name.encode() + b"\0" if name else b""
    # name, type, flags, address, contents, size, link, align
    sections = [("", 0, 0, 0, b"", 0, 0, 0), (".text", 1, text_flags, RO, text, len(text), 0, 4),
                (".rodata", 1, A, rodata_at, rodata, 8, 0, 4), (".data", 1, W | A, data_at, data, len(data), 0, 4),
                (".bss", 8, W | A, bss_at, b"", bss, 0, 4),
                (".riscv.attributes", 0x70000003, 0, 0, attributes(arch), None, 0, 1),
                (".symtab", 2, 0, 0, table, None, 7, 4), (".strtab", 3, 0, 0, strings, None, 0, 1),
                *extra_sections]
    sections = [s for s in sections if s[0] not in drop]
    names = b"\0" + b"".join(s[0].encode() + b"\0" for s in sections if s[0]) + b".shstrtab\0"
    sections.append((".shstrtab", 3, 0, 0, names, None, 0, 1))
    if segments is None:
        segments = [(1, 5), (1, 6)]
    at = 52 + 32 * len(segments)
    body, rows = b"", b""
    for name, kind_, flags_, addr, content, size, link, align in sections:
        rows += struct.pack("<10I", names.index(name.encode() + b"\0") if name else 0, kind_, flags_, addr,
                            at + len(body), len(content) if size is None else size, link, 0, align, 0)
        body += content
    head = b"\x7fELF\x01\x01\x01" + bytes(9) + struct.pack(
        "<HHIIIIIHHHHHH", kind, machine, 1, entry, 52, at + len(body), flags, 52, 32, len(segments), 40,
        len(sections), len(sections) - 1)
    return head + b"".join(struct.pack("<8I", t, 0, 0, 0, 0, 0, f, 4) for t, f in segments) + body + rows


def pack(raw=None, manifest=MANIFEST, allow_data=False, **kw):
    return cart_pack.pack(elf(**kw) if raw is None else raw, json.dumps(manifest), "app_x", allow_data)


def ram(value):
    return {**MANIFEST, "runtime": {"abi": 1, "ram_bytes": value}}


class Output(unittest.TestCase):
    def sections(self, cart):
        count = struct.unpack_from("<H", cart, 28)[0]
        out, end = {}, 64 + 16 * count
        for i in range(count):
            kind, flags, at, size, crc = struct.unpack_from("<HHIII", cart, 64 + 16 * i)
            self.assertEqual((flags, at), (0, (end + 3) // 4 * 4))
            self.assertEqual(cart[end:at], bytes(at - end))
            out[kind] = cart[at:at + size]
            self.assertEqual(zlib.crc32(out[kind]), crc)
            end = at + size
        self.assertEqual(end, len(cart))
        return out

    def test_layout(self):
        cart = pack()
        magic, version, header, isa, size, entry, ram_, stack, count = struct.unpack_from("<4sHHIIIIIH", cart)
        self.assertEqual((magic, version, header, isa), (b"CART", 1, 64, 1))
        self.assertEqual((size, entry, stack, count), (len(cart), RO, STACK, 2))
        self.assertEqual(ram_, 1024 + 96 + 100)
        self.assertEqual(struct.unpack_from("<I", cart, 60)[0], zlib.crc32(cart[:60] + cart[64:96]))
        parts = self.sections(cart)
        self.assertEqual(parts[2], b"\x13\0\0\0" * 4 + struct.pack("<II", 100, RO))
        self.assertEqual(parts[1], bytes.fromhex(
            "01000300 61707000 02000600 e5ba94e7 94a80000 03000300 312e3200 04000200 01000000"
            "05000400 0a000000 07000900 01007569 2e747265 65000000 07000400 02016b76"
            "08000700 01006175 64696f00"))

    def test_reproducible(self):
        self.assertEqual(pack(), pack())
        self.assertNotEqual(pack()[32:48], pack(state_bytes=104)[32:48])
        self.assertEqual(struct.unpack_from("<I", pack(flags=0), 8)[0], 0)

    def test_ram(self):
        need = 1024 + 96 + 100
        for declared, expected in ((0, need), (need, need), (5000, 5000)):
            self.assertEqual(struct.unpack_from("<I", pack(manifest=ram(declared)), 20)[0], expected)
        with self.assertRaisesRegex(cart_pack.PackError, "ram_bytes is 1219"):
            pack(manifest=ram(need - 1))
        cart = pack(state_bytes=0)
        self.assertEqual(struct.unpack_from("<I", cart, 20)[0], 1024 + 96)
        self.assertEqual(self.sections(cart)[2][-8:], struct.pack("<II", 0, RO))
        # state starts at a multiple of 16
        cart = pack(data=b"12345", bss=2, allow_data=True)
        self.assertEqual(struct.unpack_from("<I", cart, 20)[0], 1024 + 96 + 16 + 100)
        self.assertEqual(self.sections(cart)[3], b"12345")
        self.assertNotIn(3, self.sections(pack(bss=7, allow_data=True)))


class Refusals(unittest.TestCase):
    def refuse(self, pattern, **kw):
        with self.assertRaisesRegex(cart_pack.PackError, pattern):
            pack(**kw)

    def test_elf(self):
        self.refuse("not a 32-bit", raw=b"#!/bin/sh")
        self.refuse("not a 32-bit", raw=b"\x7fELF\x02" + elf()[5:])
        self.refuse("not a linked", kind=1)
        self.refuse("not a linked", machine=62)
        whole = elf()
        for cut in range(0, len(whole), 7):
            self.refuse(".", raw=whole[:cut])

    def test_instruction_set(self):
        self.refuse("floating-point ABI", flags=3)
        self.refuse("RV32E", flags=9)
        self.refuse("extension 'a'", arch="rv32i2p1_m2p0_a2p1")
        self.refuse("extension 'zcmp'", arch=ARCH + "_zcmp1p0")
        self.refuse("extension 'xesploop'", arch=ARCH + "_xesploop1p0")
        self.refuse("expected rv32", arch="rv64i2p1")
        self.refuse("instruction set is unknown", drop=(".riscv.attributes",))

    def test_symbols(self):
        self.refuse("undefined symbol 'malloc'", extra_symbols=[("malloc", 0, 0)])
        self.refuse("__global_pointer", extra_symbols=[("__global_pointer$", RW, 3)])
        self.refuse("'app_x' is not defined", drop=("app_x",))
        self.refuse("'__cart_state' is not defined", drop=("__cart_state",))

    def test_memory(self):
        self.refuse("writable and executable", segments=[(1, 7)])
        self.refuse("is writable", text_flags=W | A | X)
        self.refuse("constructors", extra_sections=[(".init_array", 14, W | A, RO + 64, bytes(4), 4, 0, 4)])
        self.refuse("unexpected section '.tdata'", extra_sections=[(".tdata", 1, W | A, RW, bytes(4), 4, 0, 4)])
        self.refuse(".data holds 4", data=bytes(4))
        self.refuse(".bss holds 4", bss=4)
        self.refuse(".data is at", data=bytes(4), data_at=RW + 2048, allow_data=True)
        self.refuse(".bss is at", bss=4, bss_at=RW + 2048, allow_data=True)
        self.refuse("state is at", state=RW + STACK + 96 + 4)
        self.refuse("positive multiple of 16", stack=0)
        self.refuse("positive multiple of 16", stack=1000)
        self.refuse("bytes of RAM", state_bytes=0x10000000)

    def test_entry(self):
        self.refuse("on_event is not a function", on_event=0)
        self.refuse("on_event is not a function", on_event=RO + 1)
        self.refuse("on_event is not a function", on_event=RO + 24)
        self.refuse("entry point", entry=RO + 24)
        self.refuse("entry point", entry=RO + 2, flags=0)
        for at in (RW, RO + 2, RO + 20):
            self.refuse("app_x is not a constant", entry_struct=at)

    def test_manifest(self):
        with self.assertRaises(cart_manifest_gen.ManifestError):
            pack(manifest={**MANIFEST, "id": "a/b"})

    def test_scenes(self):
        """In a field that hosts from before there were any step over."""
        plain = pack()
        cart = pack(manifest={**MANIFEST, "scenes": [
            {"id": "reading", "name": "阅读", "actions": [{"id": 64, "name": "目录"}, {"id": 67, "name": "x"}]}]})
        value = b"reading\0" + "阅读".encode() + b"\0@" + "目录".encode() + b"\0Cx\0"
        field = struct.pack("<HH", 0x8009, len(value)) + value
        self.assertIn(field, cart)
        self.assertNotIn(b"reading", plain)
        self.assertEqual(cart[:8], plain[:8])  # magic and version of the format

    def test_command_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            (tmp / "m.json").write_text(json.dumps(MANIFEST), encoding="utf-8")
            for name, raw, code in (("good", elf(), 0), ("bad", elf(bss=4), 1)):
                (tmp / "a.elf").write_bytes(raw)
                run = subprocess.run(
                    [sys.executable, str(ROOT / "tools/cart_pack.py"), str(tmp / "a.elf"), "--manifest",
                     str(tmp / "m.json"), "--entry", "app_x", "-o", str(tmp / name)], capture_output=True)
                self.assertEqual(run.returncode, code)
                self.assertEqual((tmp / name).exists(), code == 0)
                self.assertNotIn(b"Traceback", run.stderr)


if __name__ == "__main__":
    unittest.main()
