"""Refresh the labeling workbook when the bundled JS renderer is unavailable."""
from copy import copy
import json
from pathlib import Path

import openpyxl
from openpyxl.worksheet.table import TableColumn

HERE = Path(__file__).resolve().parent
path = HERE / "labels.xlsx"
catalog = json.loads((HERE / "catalog.json").read_bytes())
assets = [json.loads(line) for line in (HERE / "unique_assets.jsonl").read_text("utf-8").splitlines()]
assets.sort(key=lambda row: (row["categories"], row["original_names"].casefold()))
rules = json.loads((HERE / "format_rules.json").read_bytes())["extensions"]
workbook = openpyxl.load_workbook(path)


def update(sheet_name, headers, records):
    sheet = workbook[sheet_name]
    old_columns = sheet.max_column
    for col, header in enumerate(headers, start=1):
        cell = sheet.cell(1, col, header)
        if col > old_columns:
            cell._style = copy(sheet.cell(1, old_columns)._style)
            sheet.column_dimensions[cell.column_letter].width = 70
    for row_index, row in enumerate(records, start=2):
        for col, value in enumerate(row, start=1):
            cell = sheet.cell(row_index, col)
            cell.value = value
            if col > old_columns:
                cell._style = copy(sheet.cell(row_index, old_columns)._style)
    table = next(iter(sheet.tables.values()))
    table.ref = f"A1:{openpyxl.utils.get_column_letter(len(headers))}{len(records) + 1}"
    table.autoFilter.ref = table.ref
    while len(table.tableColumns) < len(headers):
        index = len(table.tableColumns)
        table.tableColumns.append(TableColumn(id=index + 1, name=headers[index]))


update("Labels", [
    "Original names", "Label", "Tags", "Review status", "Notes", "Category", "Format",
    "Source domains", "Occurrences", "Bytes", "Observed details", "Review flags",
    "Interpretation evidence", "Labeling prompt", "Representative path", "Asset ID (SHA-256)",
    "Interpretation notes",
], [[row[k] for k in (
    "original_names", "label", "tags", "review_status", "notes", "categories", "formats",
    "domains", "occurrences", "bytes", "details", "review_flags", "interpretation_status",
    "labeling_prompt", "representative_path", "asset_id", "interpretation_notes"
)] for row in assets])
update("Occurrences", [
    "Original name", "Kind", "Source domain", "Category", "Format", "Source container",
    "Occurrence ID", "Asset ID", "Member index", "Loader", "Bytes", "Integrity check",
    "Signature check", "Observed details", "Review flags", "Interpretation evidence",
    "Recovered path", "UTF-8 view path", "SHA-256", "Interpretation notes",
], [[row[k] for k in (
    "original_name", "kind", "domain", "category", "format_name", "source_container",
    "occurrence_id", "asset_id", "member_index", "loader", "bytes", "integrity_status",
    "signature_status", "details", "review_flags", "interpretation_status", "payload_path",
    "view_path", "sha256", "interpretation_notes"
)] for row in catalog["occurrences"]])
update("Formats", [
    "Extension", "Category", "Format", "Interpretation evidence", "Labeling prompt",
    "Evidence path", "Interpretation notes",
], [[ext, r["category"], r["format_name"], r["interpretation_status"], r["labeling_prompt"],
     ", ".join(r["evidence"]), r.get("caveat", "")] for ext, r in rules.items()])
workbook.save(path)
print(f"Updated {len(assets)} label rows and {len(catalog['occurrences'])} occurrence rows")
