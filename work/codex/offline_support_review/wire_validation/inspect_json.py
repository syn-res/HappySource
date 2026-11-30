"""Read JSON structures and compare supplied tables without printing player values."""
from pathlib import Path
import hashlib
import json
import sys

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[3]
API = HERE.parent / "sources/gameapi.hwapi.live/api/pollux"
RECOVERED = PROJECT / "work/codex/data_recovery_20261128/Data"
sys.path.insert(0, str(PROJECT))
from bfbr_decode import strip_json_comments


def sha(data):
    return hashlib.sha256(data).hexdigest()


def decode(data):
    try:
        text = data.decode("utf-8-sig")
    except UnicodeDecodeError:
        text = data.decode("cp932")
    return json.loads(strip_json_comments(text), object_pairs_hook=tuple)


fixtures = []
for path in sorted((API / "fixtures").rglob("*.json")):
    raw = path.read_bytes()
    value = json.loads(raw)
    fixtures.append({
        "path": path.relative_to(API).as_posix(), "bytes": len(raw), "sha256": sha(raw),
        "root_type": type(value).__name__,
        "root_field_names": list(value) if isinstance(value, dict) else [],
    })

index = {}
for path in RECOVERED.rglob("*.json"):
    index.setdefault(path.name.lower(), []).append(path)
tables = []
for path in sorted((API / "config").rglob("*.json")):
    raw = path.read_bytes()
    value = decode(raw)
    candidates = index.get(path.name.lower(), [])
    row = {"path": path.relative_to(API).as_posix(), "bytes": len(raw),
           "sha256": sha(raw), "matching_recovered_names": []}
    for other in candidates:
        their_raw = other.read_bytes()
        row["matching_recovered_names"].append({
            "path": other.relative_to(RECOVERED).as_posix(), "sha256": sha(their_raw),
            "byte_identical": raw == their_raw,
            "ordered_json_equal": value == decode(their_raw),
        })
    tables.append(row)

result = {"fixture_files_checked": len(fixtures), "fixtures": fixtures,
          "table_files_checked": len(tables), "tables": tables,
          "scope": "JSON parsing, shape inspection and ordered JSON comparison only. No PHP, database or HTTP execution."}
(HERE / "results.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
print(json.dumps({"fixtures": len(fixtures), "tables": len(tables),
                  "same_named_tables": sum(bool(r["matching_recovered_names"]) for r in tables),
                  "ordered_equal": sum(any(m["ordered_json_equal"] for m in r["matching_recovered_names"]) for r in tables)}, indent=2))
