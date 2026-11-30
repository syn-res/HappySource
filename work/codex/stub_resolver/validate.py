"""Run resolver checks and verify reference/analysis artifacts without mutation."""
from collections import Counter
import hashlib
import io
import json
from pathlib import Path
import unittest

import resolver

HERE = Path(__file__).resolve().parent
OUT = HERE / "output"


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(4 * 1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def main():
    OUT.mkdir(exist_ok=True)
    stream = io.StringIO()
    suite = unittest.defaultTestLoader.discover(str(HERE), pattern="test_resolver.py")
    tests = unittest.TextTestRunner(stream=stream, verbosity=2).run(suite)
    (OUT / "tests.log").write_text(stream.getvalue(), "utf-8")
    image = resolver.Image()
    audit = json.loads((resolver.ROOT / "docs/EDITABILITY_AUDIT.json").read_text("utf-8"))
    failures = []
    for item in audit["data_source_manifest"]:
        if digest(resolver.ROOT / item["path"]) != item["source_sha256"]:
            failures.append(item["path"])
    for item in audit["binary_reference"]:
        if digest(resolver.ROOT / item["path"]) != item["sha256"]:
            failures.append(item["path"])
    report = dict(tool_sha256=digest(HERE / "resolver.py"), analysis_sha256=image.sha256,
                  tests_run=tests.testsRun, test_failures=len(tests.failures), test_errors=len(tests.errors),
                  differential_x86_cases=1024,
                  data_files_checked=len(audit["data_source_manifest"]),
                  reference_binaries_checked=len(audit["binary_reference"]),
                  original_hash_failures=failures)
    scan_path = OUT / "image_scan.json"
    if scan_path.exists():
        scan = json.loads(scan_path.read_text("utf-8"))
        assert scan["image_sha256"] == image.sha256
        counts = Counter(s["reason"] for c in scan["candidates"] for s in c["stops"])
        report["scan"] = dict(candidate_count=scan["candidate_count"], stop_counts=dict(counts),
                              instruction_budget=scan["instruction_budget"],
                              tool_sha256=scan["tool_sha256"],
                              current_tool=scan["tool_sha256"] == report["tool_sha256"],
                              warning=scan["candidate_warning"])
    patch_path = OUT / "final_patch_report.json"
    if patch_path.exists():
        patch_report = json.loads(patch_path.read_text("utf-8"))
        patched = Path(patch_report["patched_image"])
        assert patched.resolve().is_relative_to(OUT.resolve())
        data = patched.read_bytes()
        expected = bytearray(image.data)
        changed = []
        for patch in patch_report["patches"]:
            address = patch["rva"]
            original, replacement = bytes.fromhex(patch["original"]), bytes.fromhex(patch["replacement"])
            assert resolver.patch_candidate(image, address) == patch
            assert image.read(address, len(original)) == original
            assert len(replacement) == len(original)
            offset = image.offset(address)
            expected[offset:offset + len(original)] = replacement
            changed.extend(range(offset, offset + len(original)))
        assert data == expected, "Unexpected byte outside declared transformations"
        assert digest(patched) == patch_report["patched_sha256"]
        report["patch"] = dict(count=len(patch_report["patches"]), sha256=digest(patched),
                               declared_byte_ranges_verified=True,
                               size_preserved=len(data) == len(image.data),
                               changed_bytes=sum(a != b for a, b in zip(data, image.data)))
    report["passed"] = tests.wasSuccessful() and not failures
    (OUT / "validation.json").write_text(json.dumps(report, indent=2) + "\n", "utf-8")
    print(json.dumps(report, indent=2))
    raise SystemExit(0 if report["passed"] else 1)


if __name__ == "__main__":
    main()
