"""Check native-case reports and original-input hashes without decoding the corpus."""
from pathlib import Path
import hashlib
import json

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


baseline = json.loads((ROOT / "docs/EDITABILITY_AUDIT.json").read_text(encoding="utf-8"))
failures = []
for item in baseline["data_source_manifest"]:
    if digest(ROOT / item["path"]) != item["source_sha256"]:
        failures.append(item["path"])
for item in baseline["binary_reference"]:
    if digest(ROOT / item["path"]) != item["sha256"]:
        failures.append(item["path"])
counts = {}
for name, expected in (("check_native", 45), ("check_dll", 8)):
    report = json.loads((HERE / "output" / (name + ".json")).read_text(encoding="utf-8"))
    assert report["passed"] == expected == len(report["cases"])
    counts[name] = expected
assert not failures, failures
report = dict(original_data_hashes_checked=len(baseline["data_source_manifest"]),
              original_binary_hashes_checked=len(baseline["binary_reference"]), failures=failures,
              bounded_checks=counts, passed=True)
(HERE / "output/verification.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
print(json.dumps(report))
