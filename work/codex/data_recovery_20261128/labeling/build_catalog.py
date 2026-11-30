"""Check recovered assets and create a catalog for labeling by content hash."""
from __future__ import annotations

from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
PACKAGE = HERE.parent
PROJECT = PACKAGE.parents[2]
sys.path.insert(0, str(PROJECT))
from bfbr_decode import strip_json_comments


def load(path):
    return json.loads(path.read_bytes())


def save(name, value):
    path = HERE / name
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def properties(items):
    values = {}
    for item in items:
        if isinstance(item, dict) and item.get("chunk") == "PS  ":
            parts = bytes.fromhex(item["raw"]).split(b"\0")
            values[parts[0].decode("ascii")] = parts[1].decode("cp932")
    return values


def text_info(path, suffix):
    data = path.read_bytes()
    try:
        text = data.decode("utf-8-sig")
        encoding = "utf-8-sig"
    except UnicodeDecodeError:
        text = data.decode("cp932")
        encoding = "cp932"
    flags = []
    detail = f"encoding={encoding}"
    if suffix in {".json", ".zson"}:
        repeated = []

        def object_pairs(pairs):
            seen = set()
            for key, _ in pairs:
                if key in seen:
                    repeated.append(key)
                seen.add(key)
            return dict(pairs)

        def reject(token):
            raise ValueError(f"Invalid JSON constant {token} in {path}")

        parsed = json.loads(strip_json_comments(text), object_pairs_hook=object_pairs,
                            parse_int=str, parse_float=str, parse_constant=reject)
        if isinstance(parsed, dict):
            detail += "; top_keys=" + " | ".join(list(parsed)[:12])
        else:
            detail += "; top_type=" + type(parsed).__name__
        if repeated:
            flags.append("repeated_json_keys")
            detail += "; repeated_keys=" + " | ".join(sorted(set(repeated)))
    return detail, flags


def inspect(path, suffix):
    with path.open("rb") as handle:
        head = handle.read(128)
    expected = {
        ".bres": [b"BRES"], ".dds": [b"DDS "], ".rrm": [bytes.fromhex("21b43201")],
        ".rra": [bytes.fromhex("dd903201")], ".rrl": [bytes.fromhex("dd903201")],
        ".rrt": [bytes.fromhex("dd903201")], ".ccp": [b"CCP\0"],
        ".spd": [b"navm", b"spd_"], ".emt": [b"EVMT"], ".mtf": [b"RIFF"],
        ".sgfx": [b"CFX", b"GFX"], ".gfx": [bytes.fromhex("01000000d78d3201")],
        ".xwb": [b"WBND"], ".xsb": [b"SDBK"], ".xgs": [b"XGSF"],
        ".jpg": [bytes.fromhex("ffd8")],
    }
    flags = []
    detail = ""
    status = "header_matched" if suffix in expected else "extension_only"
    if suffix in expected and not any(head.startswith(m) for m in expected[suffix]):
        status = "header_review"
        flags.append("unexpected_signature")
    if suffix == ".dds" and status == "header_matched":
        header_size = struct.unpack_from("<I", head, 4)[0] if len(head) >= 8 else 0
        if len(head) < 128 or header_size not in {24, 124}:
            raise ValueError(f"Invalid DDS header {path}")
        if header_size == 24:
            flags.append("nonstandard_dds_header")
        height, width = struct.unpack_from("<II", head, 12)
        mipmaps = struct.unpack_from("<I", head, 28)[0]
        pixel = head[84:88].rstrip(b"\0").decode("ascii", "backslashreplace")
        if not pixel:
            pixel = f"RGB {struct.unpack_from('<I', head, 88)[0]}bpp"
        detail = f"{width} x {height}; pixel_format={pixel}; mipmaps={mipmaps}"
    elif suffix in {".json", ".zson", ".nut", ".txt"}:
        detail, flags = text_info(path, suffix)
        status = "json_parsed" if suffix in {".json", ".zson"} else "text_decoded"
    elif suffix == ".lng":
        locale = head[32:].split(b"\0", 1)[0]
        if locale and all(32 <= b < 127 for b in locale):
            detail = "header_language=" + locale.decode("ascii")
            status = "language_header_read"
    elif suffix == ".sgfx" and status == "header_matched":
        detail = f"{head[:3].decode('ascii')}; version={head[3]}"
    elif suffix == ".spd":
        detail = "magic=" + head[:4].decode("ascii", "backslashreplace")
    elif suffix == ".mtf" and status == "header_matched":
        detail = "RIFF type=" + head[8:12].decode("ascii", "backslashreplace")
    return status, detail, flags, head.hex()


def main():
    if "--refresh-metadata" in sys.argv:
        publish_catalog(load(HERE / "catalog.json")["occurrences"])
        return
    recovery = load(PACKAGE / "manifest.json")
    archive_index = load(PACKAGE / "archive_manifest.json")
    view_index = load(PACKAGE / "json_views_manifest.json")
    rules = load(HERE / "format_rules.json")["extensions"]
    view_rows = {r["source"]: r for r in view_index["files"]}
    views = {r["source"]: str(PACKAGE / "JSON-UTF8" / r["view"]) for r in view_index["files"]}
    recovered = {r["path"]: r for r in recovery["entries"]}
    occurrences = []

    def add(relative, name, payload, sha, size, kind, loader="", member_index=None):
        domain = Path(relative).parts[0]
        suffix = Path(name).suffix.lower()
        rule = rules[suffix]
        record = {
            "occurrence_id": hashlib.sha256((kind + ":" + relative + ":" +
                                            str(member_index)).encode()).hexdigest(),
            "asset_id": sha, "kind": kind, "domain": domain,
            "category": rule["category"], "format_name": rule["format_name"],
            "original_name": name, "source_container": "Data/" + relative,
            "member_index": member_index, "payload_path": str(payload.resolve()),
            "bytes": size, "sha256": sha, "loader": loader, "signature_status": "",
            "integrity_status": "sha256_verified", "interpretation_status": rule["interpretation_status"],
            "details": "", "labeling_prompt": rule["labeling_prompt"], "evidence": rule["evidence"],
            "view_path": views.get(relative, "") if kind == "loose" else "",
            "duplicate_occurrences": 0, "review_flags": "", "extension": suffix,
            "recovery_status": recovered[relative]["status"],
        }
        if kind == "member":
            record["recovery_status"] = "archive_member"
        occurrences.append(record)

    for row in recovery["entries"]:
        name = row["path"]
        kind = "archive" if name.endswith(".bres") else "loose"
        add(name, Path(name).name, PACKAGE / "Data" / name, row["output_sha256"],
            row["output_bytes"], kind)
    for archive in archive_index["archives"]:
        manifest_path = PACKAGE / archive["manifest"]
        manifest = load(manifest_path)
        relative = archive["archive"].removeprefix("Data/")
        for index, member in enumerate(manifest["aset"]):
            if "file" not in member:
                continue
            loader = properties(member["children"]).get("cmd", "")
            add(relative, member["name"], manifest_path.parent / member["file"],
                member["sha256"], member["size"], "member", loader, index)

    groups = defaultdict(list)
    for row in occurrences:
        if row["kind"] != "archive":
            groups[row["sha256"]].append(row)
    inspected = {}
    for index, row in enumerate(occurrences, start=1):
        path = Path(row["payload_path"])
        if path.stat().st_size != row["bytes"]:
            raise ValueError(f"Size mismatch {path}")
        with path.open("rb") as handle:
            actual = hashlib.file_digest(handle, "sha256").hexdigest()
        if actual != row["sha256"]:
            raise ValueError(f"Digest mismatch {path}")
        key = (row["sha256"], row["extension"])
        if key not in inspected:
            inspected[key] = inspect(path, row["extension"])
        status, detail, flags, magic = inspected[key]
        if row["extension"] == ".spd":
            subtype = "Navigation mesh" if magic.startswith("6e61766d") else "Spatial route table"
            row["format_name"] = subtype
        row["signature_status"] = status
        row["details"] = detail
        row["duplicate_occurrences"] = len(groups[row["sha256"]]) if row["kind"] != "archive" else 0
        if (row["kind"] == "loose" and row["extension"] in {".json", ".zson"}
                and view_rows[row["source_container"].removeprefix("Data/")]["formatting"]
                == "source_format_comments_removed" and not flags):
            flags = flags + ["numeric_literals_preserved"]
        if row["recovery_status"] == "bfbr_adler_exception":
            flags = flags + ["adler_exception"]
        row["review_flags"] = " | ".join(flags)
        if index % 2000 == 0:
            print(f"Checked {index}/{len(occurrences)} asset locations", flush=True)

    publish_catalog(occurrences)


def publish_catalog(occurrences):
    recovery = load(PACKAGE / "manifest.json")
    archive_index = load(PACKAGE / "archive_manifest.json")
    rules = load(HERE / "format_rules.json")["extensions"]
    associations = load(HERE / "known_associations.json")
    recovered = {"Data/" + r["path"]: r for r in recovery["entries"]}
    groups = defaultdict(list)
    for row in occurrences:
        # Rebuild contextual hints from the owning association table on each run.
        row["details"] = row["details"].split("; container_gimmick_type=")[0].split("; stage_id=")[0]
        row["interpretation_notes"] = rules[row["extension"]].get("caveat", "")
        parent = recovered[row["source_container"]]
        flags = set(filter(None, row["review_flags"].split(" | ")))
        if row["kind"] == "member" and parent["status"] == "bfbr_adler_exception":
            flags.add("source_archive_adler_exception")
        if row["interpretation_status"] == "opaque_structure":
            flags.add("format_semantics_unresolved")
        context = associations["containers"].get(row["source_container"], {})
        if row["kind"] == "loose":
            context = associations["loose_sources"].get(row["source_container"], {})
        for key, label in (("gimmick_types", "container_gimmick_type"),
                           ("stage_ids", "stage_id"), ("stage_name_keys", "stage_name_key")):
            if context.get(key):
                row["details"] += "; " + label + "=" + " | ".join(context[key])
        row["association_evidence"] = context.get("evidence", [])
        row["review_flags"] = " | ".join(sorted(flags))
        if row["kind"] != "archive":
            groups[row["sha256"]].append(row)
    unique = []
    for sha, rows in sorted(groups.items()):
        preferred = sorted(rows, key=lambda r: (r["kind"] != "loose", r["payload_path"]))[0]
        distinct = lambda key: " | ".join(sorted({str(r[key]) for r in rows if r[key]}))
        unique.append({
            "asset_id": sha, "sha256": sha, "bytes": preferred["bytes"], "occurrences": len(rows),
            "representative_path": preferred["payload_path"],
            "original_names": distinct("original_name"), "domains": distinct("domain"),
            "categories": distinct("category"), "formats": distinct("format_name"),
            "details": distinct("details"), "interpretation_status": distinct("interpretation_status"),
            "interpretation_notes": distinct("interpretation_notes"),
            "review_flags": distinct("review_flags"), "labeling_prompt": distinct("labeling_prompt"),
            "label": "", "tags": "", "review_status": "unreviewed", "notes": "",
        })
    leaves = [row for row in occurrences if row["kind"] != "archive"]
    summary = {
        "source_files": len(recovery["entries"]), "archives": len(archive_index["archives"]),
        "archive_members": sum(r["kind"] == "member" for r in occurrences),
        "loose_assets": sum(r["kind"] == "loose" for r in occurrences),
        "occurrences": len(occurrences), "labeling_occurrences": len(leaves),
        "unique_labeling_assets": len(unique), "duplicate_leaf_copies": len(leaves) - len(unique),
        "duplicate_groups": sum(row["occurrences"] > 1 for row in unique),
        "leaf_occurrence_bytes": sum(row["bytes"] for row in leaves),
        "unique_leaf_bytes": sum(row["bytes"] for row in unique),
        "leaf_extensions": dict(sorted(Counter(r["extension"] for r in leaves).items())),
        "occurrence_categories": dict(sorted(Counter(r["category"] for r in leaves).items())),
        "unique_categories": dict(sorted(Counter(r["categories"] for r in unique).items())),
        "domains": dict(sorted(Counter(r["domain"] for r in leaves).items())),
        "signature_checks": dict(sorted(Counter(r["signature_status"] for r in occurrences).items())),
        "review_flags": dict(Counter(flag for r in leaves for flag in r["review_flags"].split(" | ") if flag)),
        "integrity_checks": "All occurrence paths read and matched to expected SHA-256 and byte size",
    }
    save("catalog.json", {"summary": summary, "occurrences": occurrences})
    save("catalog_summary.json", summary)
    with (HERE / "unique_assets.jsonl").open("w", encoding="utf-8") as handle:
        for row in unique:
            handle.write(json.dumps(row, ensure_ascii=False) + "\n")
    save("duplicates.json", [
        {"asset_id": sha, "occurrences": [r["occurrence_id"] for r in rows],
         "paths": [r["payload_path"] for r in rows]}
        for sha, rows in groups.items() if len(rows) > 1
    ])
    save("review_queue.json", [
        {"asset_id": row["asset_id"], "reasons": row["review_flags"],
         "path": row["representative_path"]}
        for row in unique if row["review_flags"]
    ])
    print(json.dumps(summary, indent=2), flush=True)


if __name__ == "__main__":
    main()
