"""Compare the recovered package with the preserved prior extraction evidence."""
from __future__ import annotations

from collections import Counter
from decimal import Decimal
import hashlib
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
PACKAGE = HERE.parent
ROOT = PACKAGE.parents[2]
sys.path.insert(0, str(ROOT))
from bfbr_decode import strip_json_comments


def read(path):
    return json.loads(path.read_bytes())


def sha(data):
    return hashlib.sha256(data).hexdigest()


def cmd_value(item):
    for child in item["children"]:
        if isinstance(child, dict) and child["chunk"] == "PS  ":
            raw = bytes.fromhex(child["raw"])
            if raw.startswith(b"cmd\0"):
                return raw[4:].split(b"\0", 1)[0].decode("utf-8")
    return None


def main():
    prior_path = ROOT / "docs/EDITABILITY_AUDIT.json"
    catalogue_path = ROOT / "work/claude/bres_catalogue.json"
    roundtrip_path = ROOT / "work/claude/bres_roundtrip_results.json"
    old = read(prior_path)
    old_entries = {r["path"].removeprefix("Data/"): r for r in old["data_source_manifest"]}
    new = read(PACKAGE / "manifest.json")
    new_entries = {r["path"]: r for r in new["entries"]}
    old_archives = {r["path"]: r for r in read(catalogue_path)["files"]}
    archives = read(PACKAGE / "archive_manifest.json")
    views = read(PACKAGE / "json_views_manifest.json")

    checks = Counter()
    differences = []
    assert old_entries.keys() == new_entries.keys()
    for name, entry in new_entries.items():
        prior = old_entries[name]
        assert (entry["source_bytes"], entry["source_sha256"]) == (
            prior["source_bytes"], prior["source_sha256"])
        checks["source_paths_and_source_hashes_equal"] += 1
        if prior.get("wrapper") == "BFBR":
            for current, previous in [("body_sha256", "body_sha256"),
                                      ("output_bytes", "decoded_bytes"),
                                      ("output_sha256", "decoded_sha256"),
                                      ("stored_adler32", "stored_adler32"),
                                      ("computed_adler32", "actual_adler32")]:
                assert entry[current] == prior[previous], (name, current)
            assert (entry["status"] == "bfbr_adler_exception") == (
                prior["decode_status"] == "adler_mismatch_only")
            checks["bfbr_payloads_and_checksums_equal"] += 1
        elif entry["status"] == "copied":
            assert entry["output_sha256"] == prior["source_sha256"]
            checks["plain_files_equal"] += 1
        else:
            differences.append({"path": name, "earlier": "plain standalone ZRES",
                                "current": "decompressed JSON text",
                                "old_bytes": prior["source_bytes"],
                                "new_bytes": entry["output_bytes"],
                                "new_sha256": entry["output_sha256"]})

    assert {r["archive"] for r in archives["archives"]} == old_archives.keys()
    padded_sizes = Counter()
    member_ext = Counter()
    old_hashes = set()
    exact_hashes = set()
    exact_sizes = {}
    padding_examples = []
    total_old_bytes = total_exact_bytes = 0
    for archive in archives["archives"]:
        prior = old_archives[archive["archive"]]
        assert (archive["archive_bytes"], archive["archive_sha256"]) == (
            prior["decoded_bytes"], prior["decoded_sha256"])
        checks["decoded_archives_equal"] += 1
        manifest_path = PACKAGE / archive["manifest"]
        manifest = read(manifest_path)
        members = [r for r in manifest["aset"] if "file" in r]
        assert len(members) == len(prior["entries"])
        for current, previous in zip(members, prior["entries"]):
            assert current["name"] == previous["name"]
            assert cmd_value(current) == previous["cmd"]
            assert current["size"] + current["pad"] == previous["bytes"]
            total_old_bytes += previous["bytes"]
            total_exact_bytes += current["size"]
            old_hashes.add(previous["sha256"])
            exact_hashes.add(current["sha256"])
            exact_sizes[current["sha256"]] = current["size"]
            member_ext[Path(current["name"]).suffix.lower()] += 1
            padded_sizes[current["pad"]] += 1
            if current["pad"]:
                payload = (manifest_path.parent / current["file"]).read_bytes()
                assert len(payload) == current["size"]
                assert sha(payload) == current["sha256"]
                assert sha(payload + bytes(current["pad"])) == previous["sha256"]
                checks["members_equal_after_restoring_container_padding"] += 1
                if len(padding_examples) < 5:
                    padding_examples.append({"archive": archive["archive"],
                                             "name": current["name"],
                                             "exact_bytes": current["size"],
                                             "container_padding_bytes": current["pad"]})
            else:
                assert current["sha256"] == previous["sha256"]
                checks["members_equal_without_padding_adjustment"] += 1

    numeric_files = []
    precision_files = []
    derived_different = []
    duplicate_value_counts = Counter()
    duplicate_examples = []
    for view in views["files"]:
        raw = (PACKAGE / "Data" / view["source"]).read_bytes()
        stripped = strip_json_comments(raw.decode(view["source_encoding"]))

        def ordered_members(pairs):
            seen = {}
            for key, value in pairs:
                if key in seen:
                    equal = seen[key] == value
                    duplicate_value_counts["equal_values" if equal else "different_values"] += 1
                    if not equal and len(duplicate_examples) < 5:
                        duplicate_examples.append({"path": view["source"], "key": key})
                seen[key] = value
            return tuple(pairs)

        json.loads(stripped, object_pairs_hook=ordered_members,
                   parse_int=str.encode, parse_float=str.encode)
        altered = []
        precision_changed = []

        def number(token):
            value = float(token) if any(c in token for c in ".eE") else int(token)
            if str(value) != token:
                altered.append(token)
                if Decimal(token) != Decimal(str(value)):
                    precision_changed.append(token)
            return value

        json.loads(stripped, parse_float=number, parse_int=number)
        if altered:
            numeric_files.append({"path": view["source"], "tokens_changed_by_old_formatting": len(altered),
                                  "example": altered[:3]})
        if precision_changed:
            precision_files.append({"path": view["source"], "tokens_rounded_by_old_formatting": len(precision_changed),
                                    "example": precision_changed[:3]})
        old_view = (json.dumps(json.loads(stripped), ensure_ascii=False, indent=2) + "\n").encode("utf-8")
        actual = (PACKAGE / "JSON-UTF8" / view["view"]).read_bytes()
        assert sha(actual) == view["view_sha256"]
        if actual != old_view:
            derived_different.append(view["source"])

    presentations = PACKAGE / "Data/json/Presentation"
    a = (presentations / "Presentation.json").read_bytes()
    b = (presentations / "Presentation.zson").read_bytes()
    assert a[25:] == b
    old_duplicate = read(roundtrip_path)
    assert old_duplicate["identical"] == 539 and not old_duplicate["failed"]
    result = {
        "evidence": {str(p.relative_to(ROOT)).replace("\\", "/"): sha(p.read_bytes())
                     for p in [prior_path, catalogue_path, roundtrip_path,
                               PACKAGE / "manifest.json", PACKAGE / "archive_manifest.json",
                               PACKAGE / "json_views_manifest.json"]},
        "checks": dict(checks), "input_version_changes": 0,
        "prior_bres_roundtrips": old_duplicate["identical"],
        "payload_representation_changes": differences,
        "archive_members": {"occurrences": sum(padded_sizes.values()),
            "unique_prior_padded_payloads": len(old_hashes), "unique_exact_payloads": len(exact_hashes),
            "repeat_occurrences_exact": sum(padded_sizes.values()) - len(exact_hashes),
            "prior_padded_bytes": total_old_bytes, "current_exact_bytes": total_exact_bytes,
            "padding_bytes": total_old_bytes - total_exact_bytes,
            "members_by_padding_length": dict(sorted(padded_sizes.items())),
            "extensions": dict(sorted(member_ext.items())), "examples": padding_examples},
        "json_views": {**views["summary"],
            "repeated_value_comparison": dict(duplicate_value_counts),
            "different_repeated_value_examples": duplicate_examples,
            "files_different_from_old_formatter": len(derived_different),
            "numeric_lexeme_files": len(numeric_files),
            "numeric_lexeme_occurrences": sum(r["tokens_changed_by_old_formatting"] for r in numeric_files),
            "numeric_value_precision_files": len(precision_files),
            "numeric_value_precision_occurrences": sum(r["tokens_rounded_by_old_formatting"] for r in precision_files),
            "numeric_lexeme_details": numeric_files, "numeric_precision_details": precision_files,
            "changed_view_paths": derived_different},
        "presentation_variants": {"same_json_after_removing_first_25_comment_bytes": True,
                                  "standalone_zres_output_bytes": len(b),
                                  "bfbr_presentation_json_bytes": len(a)},
    }
    HERE.mkdir(parents=True, exist_ok=True)
    (HERE / "comparison.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    report = f'''# Comparison with earlier extraction evidence

All 1,241 external source files match the earlier PC 1.70 source hashes and lengths. The 1,229 BFBR payloads match the earlier decoded hashes, lengths, body digests and Adler values. The same 132 Adler exceptions remain recorded. All 539 decoded BRES archives match the earlier catalogue.

The earlier BRES tool already extracted and rebuilt all 539 archives successfully. This recovery consolidates those assets into a freshly verified package with per-archive provenance and labeling access.

| Check | Earlier record | Current package |
| --- | --- | --- |
| Input files | 1,241 | 1,241, identical hashes |
| BFBR recovered payloads | 1,229 | 1,229, identical hashes |
| Decoded BRES archives | 539 | 539, identical hashes |
| Archive members | 15,613 | 15,613, same ordered names and loader categories |
| Unique archive payloads | {len(old_hashes):,}, including FB padding | {len(exact_hashes):,}, exact PI lengths |
| Loose JSON views | 560 BFBR JSON inputs | 561 including standalone ZRES |

The standalone `json/Presentation/Presentation.zson` was recorded as plain data in the earlier BFBR audit. It is now expanded from 910 to 7,487 bytes. Its content matches `Presentation.json` after removing the latter's first 25 comment bytes. Both source paths retain their identity.

The earlier BRES catalogue hashed each complete FB chunk. This package hashes the exact file length from PI size. For {checks['members_equal_after_restoring_container_padding']:,} members the older hash includes one to three zero padding bytes, totaling {total_old_bytes - total_exact_bytes:,} bytes. Restoring those bytes reproduces every old hash. The other {checks['members_equal_without_padding_adjustment']:,} member hashes match directly. The earlier documented total of {total_old_bytes:,} member bytes consequently becomes {total_exact_bytes:,} exact file bytes.

The UTF-8 views preserve {views['summary']['repeated_member_occurrences']} repeated-key occurrences across {views['summary']['files_with_repeated_members']} files. Of those occurrences, {duplicate_value_counts['different_values']} hold values different from the preceding occurrence and {duplicate_value_counts['equal_values']} repeats the same value. A plain dictionary conversion discards those occurrences. For example, `json/stage/scloP_stage_gimmick.json` contains two `gbom02_001` entries with different transforms. Numeric spelling changes under the previous formatter occur in {len(numeric_files)} files. The current views retain their original numeric tokens. In total, {len(derived_different)} views differ from the previous formatter's output. The recovered source bytes themselves retain their earlier SHA-256 values.

The package still contains the game's custom binary formats, including models, animation, collision, navigation, localization and effects. Container recovery establishes their bytes and file relationships. Format-level interpretation and scene-specific semantic labels follow the evidence in the format guides and runtime consumers.

Machine-readable checks, per-file numeric details, and SHA-256 digests for the compared reports are in [comparison.json](comparison.json). Prior owning records are `docs/EDITABILITY_AUDIT.json`, `work/claude/bres_catalogue.json`, and `work/claude/bres_roundtrip_results.json`.
'''
    (HERE / "CHANGES.md").write_text(report, encoding="utf-8")
    print(json.dumps({"checks": result["checks"], "members": result["archive_members"],
                      "json": {k:v for k,v in result["json_views"].items() if not isinstance(v,list)}} , indent=2))


if __name__ == "__main__":
    main()
