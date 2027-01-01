"""Every ambiguous or contradictory manifest is refused, and nothing is written."""
import contextlib
import copy
import io
import json
import pathlib
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools"))
import cart_manifest_gen as gen  # noqa: E402

BASE = {
    "id": "demo", "name": "Demo", "version": "1.0",
    "runtime": {"abi": 1, "ram_bytes": 1024},
    "resources": {"host_memory_min_bytes": 10, "host_memory_preferred_bytes": 20},
    "requires": {"ui.tree": 1}, "optional": {"audio": 1},
}


def run(source, *options, arch="native"):
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        (root / "m.json").write_bytes(source if isinstance(source, bytes) else source.encode())
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            code = gen.main([str(root / "m.json"), "--arch", arch, *options, "--symbol", "m", "--out-dir", str(root / "out")])
        manifest = root / "out" / "m_manifest.c"
        text = manifest.read_text(encoding="utf-8") if manifest.exists() else ""
        files = sorted(p.name for p in (root / "out").glob("*")) if (root / "out").exists() else []
        return code, err.getvalue() if code else text, files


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

    def test_contradictions(self):
        self.rejects(changed(["optional"], {"ui.tree": 1}), "both required and optional")
        self.rejects(changed(["resources", "host_memory_preferred_bytes"], 9), "is below")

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
