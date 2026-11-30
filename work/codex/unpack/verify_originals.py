"""Verify all original inputs after code recovery, against the existing audit."""
from pathlib import Path
import hashlib,json
ROOT=Path(__file__).resolve().parents[3]
audit=json.loads((ROOT/"docs/EDITABILITY_AUDIT.json").read_text("utf-8"))
def digest(path):
    h=hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda:f.read(4*1024*1024),b""):h.update(block)
    return h.hexdigest()
failures=[]
for item in audit["data_source_manifest"]:
    if digest(ROOT/item["path"])!=item["source_sha256"]:failures.append(item["path"])
for item in audit["binary_reference"]:
    if digest(ROOT/item["path"])!=item["sha256"]:failures.append(item["path"])
result=dict(data_files_checked=len(audit["data_source_manifest"]),
            reference_binaries_checked=len(audit["binary_reference"]),
            passed=not failures,failures=failures)
(Path(__file__).resolve().parent/"original_integrity.json").write_text(json.dumps(result,indent=2)+"\n","utf-8")
print(json.dumps(result,indent=2))
raise SystemExit(1 if failures else 0)
