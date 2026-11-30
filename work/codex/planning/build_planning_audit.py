"""Combine this planning pass's read-only evidence into a durable audit file.

Run from the Happy Wars workspace root with the bundled Python. This script
checks source hashes; it does not decode to disk or edit any original assets.
"""

from collections import Counter
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import struct


ROOT = Path(__file__).resolve().parents[3]
EVIDENCE = Path(__file__).resolve().parent


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(4 * 1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    assets = json.loads((EVIDENCE / "asset_audit.json").read_text("utf-8"))
    bfbr = json.loads((EVIDENCE / "bfbr_audit.json").read_text("utf-8"))
    known_bfbr = {item["path"]: item for item in bfbr["files"]}
    manifest = []
    for path in sorted((ROOT / "Data").rglob("*")):
        if not path.is_file():
            continue
        relative = path.relative_to(ROOT).as_posix()
        source_hash = sha256(path)
        item = {
            "path": relative,
            "source_bytes": path.stat().st_size,
            "source_sha256": source_hash,
        }
        if relative in known_bfbr:
            verified = known_bfbr[relative]
            if source_hash != verified["encrypted_sha256"]:
                raise ValueError(f"Source changed since BFBR audit: {relative}")
            item.update(verified)
            item["wrapper"] = "BFBR"
        else:
            with path.open("rb") as stream:
                item["magic_hex"] = stream.read(8).hex()
            item["wrapper"] = "plain"
        manifest.append(item)
    if len(manifest) != assets["data_file_count"]:
        raise ValueError("Data file count changed since asset audit")

    binary_reference = []
    for path in sorted(ROOT.iterdir()):
        if not path.is_file() or path.suffix.lower() not in (".exe", ".dll"):
            continue
        with path.open("rb") as stream:
            header = stream.read(64)
            pe_offset = struct.unpack_from("<I", header, 0x3C)[0]
            stream.seek(pe_offset)
            pe = stream.read(26)
        binary_reference.append({
            "path": path.name,
            "bytes": path.stat().st_size,
            "sha256": sha256(path),
            "pe_machine_hex": hex(struct.unpack_from("<H", pe, 4)[0]),
            "pe_optional_magic_hex": hex(struct.unpack_from("<H", pe, 24)[0]),
        })

    text_summary = {}
    for family, key in (("json", "json_parse_classification"),
                        ("nut", "nut_classification")):
        entries = assets[key]
        text_summary[family] = {
            "count": len(entries),
            "selected_encoding_counts": dict(Counter(
                item["first_successful_text_encoding"] for item in entries)),
            "unchanged_byte_roundtrip_pass": sum(
                bool(item["encoding_roundtrip_exact"]) for item in entries),
        }
        if family == "json":
            text_summary[family]["comment_stripped_json_parse_pass"] = sum(
                bool(item["json_after_encoding_and_comments"]) for item in entries)

    copy_summary = []
    for copy in assets["copy_comparisons"]:
        checks = copy.get("comparison", [])
        copy_summary.append({
            "root": copy["root"],
            "files": copy["files"],
            "data_files": copy.get("data_files", 0),
            "hashes_compared": sum("same_sha256" in item for item in checks),
            "hashes_equal": sum(item.get("same_sha256") is True for item in checks),
            "hash_differences": [item["path"] for item in checks
                                 if item.get("same_sha256") is False],
            "not_hash_compared": [item["path"] for item in checks
                                  if "same_sha256" not in item],
            "scope_note": "Copy comparison was bounded to files below 100 MB; not a blanket byte-identity claim.",
        })

    report = Path("C:/Users/Perfectsyn/Downloads/Happy Wars BFBR Decoding — Process and Results.pdf")
    summary = {
        "schema_version": 1,
        "audited_at_utc": datetime.now(timezone.utc).isoformat(),
        "workspace": str(ROOT),
        "user_goal": "Fully editable resources and gameplay, including a full source rebuild.",
        "operation": "Read-only source inspection and in-memory recovery; planning artifacts written separately.",
        "source_report": {"path": str(report), "sha256": sha256(report), "pages_reviewed": [1, 2, 3, 4]},
        "data_file_count": len(manifest),
        "data_bytes": sum(item["source_bytes"] for item in manifest),
        "by_extension": assets["by_extension"],
        "bfbr_verification": {key: bfbr[key] for key in (
            "scope", "method", "counts", "by_suffix", "zlib_header_counts",
            "anomaly_summary", "errors")},
        "text_encoding_verification": text_summary,
        "loose_source_or_authoring_files": assets["loose_source_or_authoring_files"],
        "source_availability_note": "No loose client source/build project found in the inspected workspace; source elsewhere and replacement-runtime feasibility remain unaudited.",
        "copy_comparisons": copy_summary,
        "representative_bres_samples": [item for item in assets["samples"]
                                       if item["path"].endswith(".bres")],
        "recovered_image_validation": assets["recovered_image_validation"],
        "binary_reference": binary_reference,
        "external_reference": {
            "url": "https://github.com/renozix/happy-wars-server/blob/main/README.md",
            "checked_date": "2026-10-28",
            "scope": "README describes a REST backend reimplementation for Steam PC v1.63; not client/engine source. Compatibility with local 1.70 not tested.",
        },
        "unverified": [
            "BFBR encoder and edited-resource game acceptance",
            "Game handling or producer cause of the nonstandard Adler trailers",
            "BRES full parsing, rebuilding, and complete embedded-format coverage",
            "Squirrel interpreter version, native bindings, and syntax/runtime compatibility",
            "Original client source availability and reproducible engine build",
            "Replacement runtime, middleware dependencies, and gameplay parity",
            "Launcher integrity behavior and service/multiplayer compatibility",
        ],
        "detailed_evidence_paths": [
            "work/codex/planning/asset_audit.json",
            "work/codex/planning/bfbr_audit.json",
        ],
        "data_source_manifest": manifest,
    }
    output = ROOT / "docs" / "EDITABILITY_AUDIT.json"
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", "utf-8")
    print(f"Saved {output}")
    print(f"Verified {len(manifest)} source files; {len(known_bfbr)} BFBR hashes unchanged")
    print(f"Recorded {len(binary_reference)} root executable/DLL reference hashes")
    print(json.dumps(text_summary, indent=2))


if __name__ == "__main__":
    main()
