"""Hash-gated, read-only Dress-Up native evidence extraction.

Run from the project root with the bundled Python. Outputs remain in this
private directory. The original client is never started or modified.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "work/codex/ui_controller"))
import ui_xrefs
from followup_analyzer import linear_dump

resolver = ui_xrefs.resolver
POOL_RANGES = ((0x13E8200, 0x800), (0x13EB000, 0xA00),
               (0x13EF200, 0x500), (0x13F6100, 0x200))
ITEM_FIELDS = {"equip", "isNew", "rare", "value", "reserve", "type", "name",
               "profileIndex", "partIndex", "elements", "jobStyle", "set", "id", "icon"}


def catalog(image):
    result = []
    for start, size in POOL_RANGES:
        for match in re.finditer(rb"[ -~]{2,}\x00", image.read(start, size)):
            value = match.group()[:-1].decode("ascii")
            rva = start + match.start()
            if value.startswith("_root.") or value.startswith("%") or value in ITEM_FIELDS:
                result.append(dict(rva=rva, text=value,
                                   xrefs=ui_xrefs.confirmed_xrefs(image, rva)))
    return result


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument("--catalog", action="store_true")
    parser.add_argument("--trace", action="append", default=[], metavar="LABEL=RVA")
    parser.add_argument("--linear", action="append", default=[], metavar="LABEL=RVA:SIZE")
    parser.add_argument("--limit", type=int, default=1600)
    args = parser.parse_args()
    image = resolver.Image()
    out = HERE / "output"
    out.mkdir(exist_ok=True)
    provenance = dict(image_sha256=image.sha256, image_base=image.base,
                      tool_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                      resolver_sha256=hashlib.sha256(Path(resolver.__file__).read_bytes()).hexdigest())
    if args.catalog:
        rows = catalog(image)
        (out / "root_catalog.json").write_text(json.dumps(dict(**provenance, strings=rows), indent=2) + "\n", "utf-8")
        for row in rows:
            refs = ",".join(hex(x["rva"]) for x in row["xrefs"])
            print(f"{row['rva']:#x} {row['text']} -> {refs}")
    for spec in args.trace:
        label, value = spec.split("=", 1)
        if not re.fullmatch(r"[a-z0-9_]+", label):
            raise ValueError("Trace labels must be lowercase letters, numbers or underscores")
        rva = int(value, 0)
        report = dict(**provenance, traces=[resolver.walk(image, rva, args.limit, cfg=True)],
                      limitations=["Calls are not entered. Conditional paths are an overapproximation.",
                                   "A fragment entry need not be an original function entry.",
                                   "Unknown indirect transfers remain unresolved."])
        (out / f"{label}.json").write_text(json.dumps(report, indent=2) + "\n", "utf-8")
        (out / f"{label}.asm").write_text(resolver.render(report), "utf-8")
        print(label, report["traces"][0]["instruction_count"], "instructions")
    for spec in args.linear:
        label, values = spec.split("=", 1)
        if not re.fullmatch(r"[a-z0-9_]+", label):
            raise ValueError("Linear labels must be lowercase letters, numbers or underscores")
        rva, size = (int(x, 0) for x in values.split(":"))
        (out / f"{label}.txt").write_text(linear_dump(image, rva, size), "utf-8")


if __name__ == "__main__":
    main()
