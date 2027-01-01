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
    "runtime": {"abi": 1, "arch": "native", "ram_bytes": 1024},
    "resources": {"host_memory_min_bytes": 10, "host_memory_preferred_bytes": 20},
    "requires": {"ui.tree": 1}, "optional": {"audio": 1},
}


def run(source):
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        (root / "m.json").write_bytes(source if isinstance(source, bytes) else source.encode())
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            code = gen.main([str(root / "m.json"), "--symbol", "m", "--out-dir", str(root / "out")])
        files = sorted(p.name for p in (root / "out").glob("*")) if (root / "out").exists() else []
        return code, err.getvalue(), files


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
            code, err, files = run(source)
            self.assertEqual((code, err, files), (0, "", ["m_manifest.c", "m_manifest.h"]))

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
        for missing in (["id"], ["name"], ["runtime"], ["runtime", "abi"], ["runtime", "arch"]):
            self.rejects(changed(missing, None), missing[-1])

    def test_contradictions(self):
        self.rejects(changed(["optional"], {"ui.tree": 1}), "both required and optional")
        self.rejects(changed(["resources", "host_memory_preferred_bytes"], 9), "is below")
        self.rejects(changed(["runtime", "image_bytes"], 4), "must be 0 for native")
        self.rejects(changed(["runtime", "arch"], "xtensa"), "runtime.arch")

    def test_limits(self):
        self.rejects(changed(["id"], "a" * 32), "at most 31")
        self.rejects(changed(["id"], "a b"), "may use only")
        self.rejects(changed(["name"], "字" * 16), "at most 47")
        self.rejects(changed(["name"], "a\nb"), "control characters")
        self.rejects(json.dumps(BASE).replace('"Demo"', '"\\ud800"'), "not valid Unicode")
        self.rejects(changed(["requires"], {"s" * 24: 1}), "at most 23")
        self.rejects(changed(["requires"], {f"s{i}": 1 for i in range(17)}), "at most 16")


if __name__ == "__main__":
    unittest.main()
