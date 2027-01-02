"""Every ambiguous or contradictory manifest is refused, and nothing is written."""
import contextlib
import copy
import io
import json
import pathlib
import struct
import sys
import tempfile
import unittest
import zlib

sys.dont_write_bytecode = True
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools"))
import cart_manifest_gen as gen  # noqa: E402

BASE = {
    "id": "demo", "name": "Demo", "version": "1.0",
    "runtime": {"abi": 1, "ram_bytes": 1024},
    "resources": {"host_memory_min_bytes": 10, "host_memory_preferred_bytes": 20},
    "requires": {"ui.tree": 1}, "optional": {"audio": 1},
}


def run(source, *options, arch="native", icon=None):
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        if icon is not None:
            (root / "i.png").write_bytes(icon)
        (root / "m.json").write_bytes(source if isinstance(source, bytes) else source.encode())
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            code = gen.main([str(root / "m.json"), "--arch", arch, *options, "--symbol", "m", "--out-dir", str(root / "out")])
        manifest = root / "out" / "m_manifest.c"
        text = manifest.read_text(encoding="utf-8") if manifest.exists() else ""
        files = sorted(p.name for p in (root / "out").glob("*")) if (root / "out").exists() else []
        return code, err.getvalue() if code else text, files


def png(pixel, colour=0, side=96, filtered=0, depth=8, interlaced=0):
    """pixel(x, y) gives the channels. Filter 0 to 4 as in the standard."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    n = len(pixel(0, 0))
    raw, before = bytearray(), bytes(side * n)
    for y in range(side):
        row = bytes(v for x in range(side) for v in pixel(x, y))
        raw.append(filtered)
        for i, v in enumerate(row):
            a, b, c = row[i - n] if i >= n else 0, before[i], before[i - n] if i >= n else 0
            p = a + b - c
            near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            raw.append((v - (0, a, b, (a + b) // 2, near)[filtered]) & 255)
        before = row
    head = struct.pack(">IIBBBBB", side, side, depth, colour, 0, 0, interlaced)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"tEXt", b"x") +
            chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b""))


def changed(path, value):
    m = copy.deepcopy(BASE)
    *parents, last = path
    obj = m
    for key in parents:
        obj = obj[key]
    if value is None:
        del obj[last]
    else:
        obj[last] = value
    return json.dumps(m)


class ManifestGen(unittest.TestCase):
    def rejects(self, source, message):
        code, err, files = run(source)
        self.assertEqual(code, 1, source)
        self.assertIn(message, err)
        self.assertEqual(files, [])

    def test_accepts(self):
        for source in (json.dumps(BASE), changed(["resources"], None), changed(["requires"], None),
                       changed(["resources", "host_memory_preferred_bytes"], 0),
                       changed(["resources", "host_memory_preferred_bytes"], 2**32 - 1),
                       changed(["id"], "a" * 31), changed(["name"], "字" * 15)):
            code, _, files = run(source)
            self.assertEqual((code, files), (0, ["m_manifest.c", "m_manifest.h"]))

    def test_numbers(self):
        text = json.dumps(BASE)
        for field in ('"host_memory_min_bytes": 10', '"ram_bytes": 1024', '"abi": 1', '"ui.tree": 1'):
            name = field.split(":")[0]
            for bad in ("-1", "1.5", "1.0", "1e3", '"12"', "true", "null", "[1]", "4294967296",
                        "99999999999999999999"):
                with self.subTest(field=name, value=bad):
                    self.assertIn(field, text)
                    self.rejects(text.replace(field, f"{name}: {bad}", 1), "")
            self.rejects(text.replace(field, f"{name}: NaN", 1), "NaN")
            self.rejects(text.replace(field, f"{name}: 010", 1), "invalid JSON")
        self.rejects(changed(["runtime", "abi"], 0), "runtime.abi")
        self.rejects(changed(["requires", "ui.tree"], 0), "requires.ui.tree")
        self.rejects(changed(["requires", "ui.tree"], 65536), "requires.ui.tree")

    def test_structure(self):
        text = json.dumps(BASE)
        self.rejects(text.replace('"ui.tree": 1', '"ui.tree": 1, "ui.tree": 2'), "repeated key")
        self.rejects(text + " x", "invalid JSON")
        self.rejects("[]", "expected a JSON object")
        self.rejects("", "invalid JSON")
        self.rejects(b"\xff", "")
        self.rejects(changed(["typo"], 1), "unknown field 'typo'")
        self.rejects(changed(["runtime", "ram"], 1), "unknown field 'ram'")
        self.rejects(changed(["resources"], [1]), "resources: expected an object")
        for missing in (["id"], ["name"], ["runtime"], ["runtime", "abi"]):
            self.rejects(changed(missing, None), missing[-1])

    def test_icon(self):
        def grey(x, y):
            return (x * 5 + y * 3) % 16 * 17
        want = bytes(grey(x, y) // 17 << 4 | grey(x + 1, y) // 17 for y in range(96) for x in range(0, 96, 2))
        for kind in range(5):
            self.assertEqual(gen.icon(png(lambda x, y: (grey(x, y),), filtered=kind), "i"), want)
            self.assertEqual(gen.icon(png(lambda x, y: (grey(x, y),) * 3 + (255,), 6, filtered=kind), "i"), want)
        self.assertEqual(gen.icon(png(lambda x, y: (grey(x, y),) * 3, 2), "i"), want)
        self.assertEqual(gen.icon(png(lambda x, y: (0, 255 - grey(x, y)), 4), "i"), want)  # transparent is white
        self.assertEqual(gen.icon(png(lambda x, y: (0, 0, 0, 0), 6), "i"), b"\xff" * 4608)

        source = changed(["icon"], "i.png")
        good = png(lambda x, y: (0,))
        code, text, _ = run(source, icon=good)
        self.assertEqual(code, 0)
        self.assertIn("const uint8_t m_icon[4608] = {", text)
        self.assertNotIn("m_icon", run(json.dumps(BASE))[1])
        for bad, why in ((png(lambda x, y: (0,), side=48), "48 x 48"), (b"GIF89a", "not a PNG"),
                         (png(lambda x, y: (0,), 3), "palette"), (png(lambda x, y: (0,), interlaced=1), "interlacing"),
                         (png(lambda x, y: (0,), depth=16), "8 bits"), (good[:60], "damaged"), (good[:20], "damaged"),
                         (good[:-30] + bytes(30), "damaged")):
            code, err, files = run(source, icon=bad)
            self.assertEqual((code, files), (1, []))
            self.assertIn(why, err)
        self.assertEqual(run(source)[0], 1)  # not there
        for name in ("../i.png", "/i.png", "", "a/b.png"):
            self.rejects(changed(["icon"], name), "icon")

    def test_contradictions(self):
        self.rejects(changed(["optional"], {"ui.tree": 1}), "both required and optional")
        self.rejects(changed(["resources", "host_memory_preferred_bytes"], 9), "is below")

    def test_scenes(self):
        good = [{"id": "reading", "name": "阅读", "actions": [{"id": 64, "name": "目录"}, {"id": 127, "name": "书签"}]},
                {"id": "playing", "name": "播放"}]
        self.assertNotIn("scene", run(json.dumps(BASE))[1])
        text = run(changed(["scenes"], good))[1]
        self.assertIn("const cart_scene_list_t m_scenes = {scenes, 2u};", text)
        self.assertIn("{64u, ", text)
        self.assertIn("{127u, ", text)
        for bad, why in (({}, "expected a list"), ([1], "expected an object"), (good * 2, "twice"), (good * 3, "at most 4"),
                         ([{"id": "a", "name": "A", "keys": 1}], "unknown field 'keys'"), ([{"id": "a"}], "scenes[0].name"),
                         ([{"id": "a/b", "name": "A"}], "may use only"), ([{"id": "a" * 16, "name": "A"}], "at most 15"),
                         ([{"id": "a", "name": "字" * 8}], "at most 23")):
            self.rejects(changed(["scenes"], bad), why)
        for bad, why in (([{"id": 63, "name": "A"}], "scenes[0].actions[0]"), ([{"id": 128, "name": "A"}], "id"),
                         ([{"id": 64, "name": ""}], "name"), ([{"id": 64, "name": "A"}] * 2, "twice"),
                         ([{"id": 64 + i, "name": "A"} for i in range(9)], "at most 8")):
            self.rejects(changed(["scenes"], [{"id": "a", "name": "A", "actions": bad}]), why)

    def test_build_options(self):
        # One file serves every target; only the build knows these two values.
        source = json.dumps(BASE)
        self.rejects(changed(["runtime", "arch"], "native"), "unknown field 'arch'")
        self.rejects(changed(["runtime", "image_bytes"], 4), "unknown field 'image_bytes'")
        native, rv32 = run(source), run(source, "--image-bytes", "4096", arch="rv32im")
        self.assertIn(".arch = CART_ARCH_NATIVE,\n", native[1])
        self.assertIn(".image_bytes = 0u,\n", native[1])
        self.assertEqual(rv32[1], native[1].replace("CART_ARCH_NATIVE", "CART_ARCH_RV32IM")
                         .replace(".image_bytes = 0u", ".image_bytes = 4096u"))
        for arch, size in (("native", "4"), ("xtensa", "0"), ("rv32im", "-1"),
                           ("rv32im", "4294967296"), ("rv32im", "1.5")):
            with self.subTest(arch=arch, size=size), self.assertRaises(SystemExit):
                run(source, f"--image-bytes={size}", arch=arch)

    def test_limits(self):
        self.rejects(changed(["id"], "a" * 32), "at most 31")
        self.rejects(changed(["id"], "a b"), "may use only")
        for bad_id in (".", "..", ".hidden", "-dash", "_under"):
            self.rejects(changed(["id"], bad_id), "may use only")
            self.rejects(changed(["requires"], {bad_id: 1}), "may use only")
        self.rejects(changed(["name"], "字" * 16), "at most 47")
        self.rejects(changed(["name"], "a\nb"), "control characters")
        self.rejects(json.dumps(BASE).replace('"Demo"', '"\\ud800"'), "not valid Unicode")
        self.rejects(changed(["requires"], {"s" * 24: 1}), "at most 23")
        self.rejects(changed(["requires"], {f"s{i}": 1 for i in range(17)}), "at most 16")
        source = json.dumps(BASE)
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "m.json"
            path.write_text(source, encoding="utf-8")
            for sym in ("_bad", "1bad", "bad-sym"):
                with self.subTest(symbol=sym), self.assertRaises(SystemExit):
                    gen.main([str(path), "--arch", "native", "--symbol", sym,
                              "--out-dir", str(pathlib.Path(tmp) / "out")])


if __name__ == "__main__":
    unittest.main()
