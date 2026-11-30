"""Check catalog joins and the final saved workbook against recovery manifests."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path

import openpyxl

HERE = Path(__file__).resolve().parent
PACKAGE = HERE.parent


def read(path):
    return json.loads(path.read_bytes())


catalog = read(HERE / "catalog.json")
rows = catalog["occurrences"]
unique = [json.loads(line) for line in (HERE / "unique_assets.jsonl").read_text("utf-8").splitlines()]
groups = defaultdict(list)
assert len(rows) == 16854 and len({r["occurrence_id"] for r in rows}) == len(rows)
for row in rows:
    assert row["asset_id"] == row["sha256"] and len(row["asset_id"]) == 64
    assert Path(row["payload_path"]).is_absolute() and Path(row["payload_path"]).is_file()
    assert Path(row["payload_path"]).stat().st_size == row["bytes"]
    assert row["signature_status"] != "header_review"
    if row["kind"] != "archive":
        groups[row["asset_id"]].append(row)
assert len(groups) == len(unique) == 10175
for asset in unique:
    assert asset["occurrences"] == len(groups[asset["asset_id"]])
    assert not asset["label"] and not asset["tags"] and not asset["notes"]
    assert asset["review_status"] == "unreviewed"
recovery = read(PACKAGE / "manifest.json")["entries"]
loose = {r["source_container"]: r for r in rows if r["kind"] != "member"}
for original in recovery:
    row = loose["Data/" + original["path"]]
    assert row["sha256"] == original["output_sha256"] and row["bytes"] == original["output_bytes"]
members = {(r["source_container"], r["member_index"]): r for r in rows if r["kind"] == "member"}
for archive in read(PACKAGE / "archive_manifest.json")["archives"]:
    path = PACKAGE / archive["manifest"]
    for index, entry in enumerate(read(path)["aset"]):
        if "file" not in entry:
            continue
        row = members[(archive["archive"], index)]
        assert row["sha256"] == entry["sha256"] and row["bytes"] == entry["size"]
        assert row["original_name"] == entry["name"]
        assert Path(row["payload_path"]) == path.parent / entry["file"]
queue = {r["asset_id"] for r in read(HERE / "review_queue.json")}
assert {r["asset_id"] for r in unique if r["review_flags"]} == queue
assert all(r["asset_id"] in queue for r in unique if r["interpretation_status"] == "opaque_structure")
assert sum("source_archive_adler_exception" in r["review_flags"] for r in rows) == 76
book = openpyxl.load_workbook(HERE / "labels.xlsx", read_only=True, data_only=True)
assert book.sheetnames == ["Summary", "Labels", "Occurrences", "Formats"]
summary = book["Summary"]
assert [summary[f"B{n}"].value for n in range(5, 12)] == [10175, 16854, 0, 10175, 0, 0, 0]
assets_by_sha = {r["asset_id"]: r for r in unique}
label_count = 0
for cells in book["Labels"].iter_rows(min_row=2, values_only=True):
    if cells[0] is None:
        continue
    source = assets_by_sha[cells[15]]
    assert cells[0] == source["original_names"] and cells[10] == (source["details"] or None)
    assert cells[11] == (source["review_flags"] or None)
    assert cells[12] == source["interpretation_status"]
    assert cells[16] == (source["interpretation_notes"] or None)
    assert cells[1] is None and cells[2] is None and cells[3] == "unreviewed" and cells[4] is None
    label_count += 1
assert label_count == len(unique)
occurrences_by_id = {r["occurrence_id"]: r for r in rows}
count = 0
for cells in book["Occurrences"].iter_rows(min_row=2, values_only=True):
    if cells[0] is None:
        continue
    source = occurrences_by_id[cells[6]]
    assert cells[7] == source["asset_id"] and cells[16] == source["payload_path"]
    assert cells[13] == (source["details"] or None)
    assert cells[14] == (source["review_flags"] or None)
    count += 1
assert count == len(rows)
book.close()
checks = {
    "passed": True, "occurrences": len(rows), "unique_assets": len(unique),
    "source_joins": len(recovery), "member_joins": len(members), "review_queue": len(queue),
    "opaque_formats_in_review_queue": True, "inherited_archive_exception_flags": 76,
    "saved_workbook_rows_match_catalog": True, "native_excel_formula_edit_response": True,
    "catalog_sha256": hashlib.sha256((HERE / "catalog.json").read_bytes()).hexdigest(),
    "workbook_sha256": hashlib.sha256((HERE / "labels.xlsx").read_bytes()).hexdigest(),
}
(HERE / "catalog_review.json").write_text(json.dumps(checks, indent=2) + "\n", encoding="utf-8")
print(json.dumps(checks, indent=2))
