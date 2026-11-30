"""Tests for the BRES prototype. Usage: python test_bres_tool.py [--corpus TMPDIR]

Unit tests use synthetic containers. --corpus extracts every Data/**/*.bres into
TMPDIR one at a time, packs it back, compares bytes, and deletes the extraction.
"""
import hashlib
import json
import shutil
import sys
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import bres  # noqa: E402
import bres_tool  # noqa: E402


def ps(key, value):
    raw = key.encode() + b"\0" + value.encode() + b"\0"
    return bres.Chunk(b"PS  ", raw + bytes(-len(raw) % 4))


def entry(name, payload, cmd="stage"):
    kids = [bres.Chunk(b"PI  ", b"size\0" + len(payload).to_bytes(4, "little") + bytes(3)),
            ps("name", name)]
    if cmd:
        kids.append(ps("cmd", cmd))
    kids.append(bres.Chunk(b"FB  ", payload + bytes(-len(payload) % 4)))
    return bres.Chunk(b"FILE", children=kids)


def sample():
    return bres.build(bres.Chunk(b"BRES", children=[
        bres.Chunk(b"INFO", bytes.fromhex("0000000044332211")),
        bres.Chunk(b"ASET", children=[ps("name", "t"), ps("target", "Win32"),
                                      entry("CM:a.json", b"{}\r\n12345"),
                                      entry("b.dds", b"DDS " + bytes(8), cmd=None)])]))


class Tests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def test_roundtrip_unchanged(self):
        data = sample()
        bres_tool.extract(data, self.tmp / "x")
        self.assertEqual(bres_tool.pack(self.tmp / "x"), data)
        self.assertTrue((self.tmp / "x" / "CM%3Aa.json").exists())

    def test_edit_resizes_and_repads(self):
        bres_tool.extract(sample(), self.tmp / "x")
        (self.tmp / "x" / "CM%3Aa.json").write_bytes(b"{\"k\": 1}")
        root = bres.parse(bres_tool.pack(self.tmp / "x"))
        f = root.find(b"ASET")[0].find(b"FILE")[0]
        self.assertEqual(bres.pi_value(f.prop("size")), 8)
        self.assertEqual(f.find(b"FB  ")[0].data, b"{\"k\": 1}")
        bres_tool.extract(bres.build(root), self.tmp / "y")  # still well-formed

    def test_rejects_overrun_and_trailing(self):
        data = bytearray(sample())
        data[4:8] = (len(data)).to_bytes(4, "little")  # clears container bit too
        with self.assertRaises(bres.BresError):
            bres.parse(bytes(data))
        with self.assertRaises(bres.BresError):
            bres.parse(sample() + b"\0\0\0")

    def test_rejects_nonzero_padding(self):
        data = bytearray(sample())
        i = data.index(b"12345") + 5
        data[i] = 1
        with self.assertRaises(bres.BresError):
            bres_tool.extract(bytes(data), self.tmp / "x")

    def test_safe_name(self):
        self.assertEqual(bres_tool.safe_name("CM:a%b"), "CM%3Aa%25b")
        self.assertEqual(bres_tool.safe_name("a."), "a.%00")


def corpus(tmp: Path) -> int:
    t0 = time.time()
    results = {"identical": 0, "failed": []}
    for src in sorted((ROOT / "Data").rglob("*.bres")):
        rel = src.relative_to(ROOT).as_posix()
        work = tmp / "x"
        try:
            data = bres_tool.load_bres(src)
            m = bres_tool.extract(data, work)
            packed = bres_tool.pack(work)
            if packed == data and m["source_sha256"] == hashlib.sha256(packed).hexdigest():
                results["identical"] += 1
            else:
                results["failed"].append(rel)
        except Exception as e:  # report every file rather than stop
            results["failed"].append(f"{rel}: {type(e).__name__}: {e}")
        finally:
            shutil.rmtree(work, ignore_errors=True)
    results["seconds"] = round(time.time() - t0, 1)
    (HERE / "bres_roundtrip_results.json").write_text(json.dumps(results, indent=1))
    print(json.dumps(results, indent=1))
    return 0 if not results["failed"] else 1


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--corpus":
        sys.exit(corpus(Path(sys.argv[2])))
    unittest.main()
