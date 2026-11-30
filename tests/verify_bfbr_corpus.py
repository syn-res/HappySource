"""Verify the patched decoder against the complete, preserved Happy Wars corpus.

Run from any directory with the bundled Python, preferably with ``-B``.
Original files are read only. Results are saved to
``work/codex/decoder_fixes/corpus_results.json`` relative to the workspace.
The previous planning audit is an independent baseline, never overwritten.
"""

from __future__ import annotations

from collections import Counter, defaultdict
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import sys
from time import perf_counter


ROOT = Path(__file__).resolve().parents[1]
BASELINE = ROOT / "docs" / "EDITABILITY_AUDIT.json"
REPORT = ROOT / "work" / "codex" / "decoder_fixes" / "corpus_results.json"
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))

from bfbr_decode import BfbrDecodeError, decode_bfbr, strict_json  # noqa: E402


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(4 * 1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def main() -> int:
    started = perf_counter()
    baseline = json.loads(BASELINE.read_text("utf-8"))
    manifest = baseline["data_source_manifest"]
    counts = Counter()
    by_suffix = defaultdict(Counter)
    encodings = Counter()
    strict_errors = Counter()
    failures = []
    results = []

    def fail(path: str, check: str, detail: str) -> None:
        failures.append({"path": path, "check": check, "detail": detail})

    expected_paths = {item["path"] for item in manifest}
    current_paths = {path.relative_to(ROOT).as_posix()
                     for path in (ROOT / "Data").rglob("*") if path.is_file()}
    for path in sorted(expected_paths - current_paths):
        fail(path, "baseline_coverage", "Baseline input is missing")
    for path in sorted(current_paths - expected_paths):
        fail(path, "baseline_coverage", "Input was not present in the baseline")

    for entry in manifest:
        relative = entry["path"]
        path = ROOT / relative
        try:
            data = path.read_bytes()
        except OSError as error:
            fail(relative, "source_read", str(error))
            continue
        counts["source_files_checked"] += 1
        source_hash = hashlib.sha256(data).hexdigest()
        source_unchanged = (source_hash == entry["source_sha256"]
                            and len(data) == entry["source_bytes"])
        if not source_unchanged:
            fail(relative, "source_hash", "Current bytes differ from the planning baseline")
            continue
        counts["source_hashes_unchanged"] += 1
        is_bfbr = data.startswith(b"BFBR")
        if is_bfbr != (entry.get("wrapper") == "BFBR"):
            fail(relative, "wrapper_classification", "Header differs from baseline classification")
            continue
        if not is_bfbr:
            continue

        counts["bfbr_files"] += 1
        suffix = path.suffix.lower()
        family = by_suffix[suffix]
        family["bfbr"] += 1
        expected_anomaly = entry["decode_status"] == "adler_mismatch_only"
        row = {"path": relative, "source_sha256": source_hash}
        strict_data = None
        try:
            # This is the default API: no recovery flag and the original bytes return type.
            strict_data = decode_bfbr(data)
            if not isinstance(strict_data, bytes):
                raise TypeError("Default decode_bfbr() did not return bytes")
            counts["strict_pass"] += 1
            family["strict_pass"] += 1
            row["strict_status"] = "pass"
            if expected_anomaly:
                fail(relative, "strict_rejection", "Known Adler anomaly passed without recovery")
        except BfbrDecodeError as error:
            row["strict_status"] = error.code
            strict_errors[error.code] += 1
            if not expected_anomaly or error.code != "ADLER_MISMATCH":
                fail(relative, "strict_decode", f"{error.code}: {error}")
            else:
                counts["strict_adler_rejected"] += 1
                family["strict_adler_rejected"] += 1
        except Exception as error:
            row["strict_status"] = type(error).__name__
            fail(relative, "strict_decode", f"{type(error).__name__}: {error}")

        try:
            recovered = decode_bfbr(data, recover_adler=True, return_metadata=True)
            if not isinstance(recovered.data, bytes):
                raise TypeError("DecodeResult.data is not bytes")
            counts["recovery_mode_pass"] += 1
            family["recovery_mode_pass"] += 1
            decoded_hash = hashlib.sha256(recovered.data).hexdigest()
            row.update({
                "decoded_sha256": decoded_hash,
                "decoded_bytes": len(recovered.data),
                "recovered_adler": recovered.recovered_adler,
                "stored_adler32": (f"{recovered.stored_adler32:08x}"
                                   if recovered.stored_adler32 is not None else None),
                "computed_adler32": (f"{recovered.computed_adler32:08x}"
                                     if recovered.computed_adler32 is not None else None),
            })
            if decoded_hash != entry["decoded_sha256"]:
                fail(relative, "decoded_hash", "Recovered bytes differ from prior independent audit")
            if len(recovered.data) != entry["decoded_bytes"]:
                fail(relative, "decoded_length", "Recovered length differs from prior independent audit")
            if bool(recovered.recovered_adler) != expected_anomaly:
                fail(relative, "recovery_metadata", "Recovery status differs from known anomaly status")
            if recovered.recovered_adler:
                counts["recovered_adler"] += 1
                family["recovered_adler"] += 1
            if row["stored_adler32"] != entry["stored_adler32"]:
                fail(relative, "stored_adler_metadata", "Stored checksum differs from prior audit")
            if row["computed_adler32"] != entry["actual_adler32"]:
                fail(relative, "computed_adler_metadata", "Computed checksum differs from prior audit")
            if strict_data is not None and strict_data != recovered.data:
                fail(relative, "strict_recovery_equality", "Strict and recovery mode bytes differ")

            if suffix == ".json":
                view = strict_json(recovered.data, return_metadata=True)
                json.loads(view.data.decode("utf-8"))
                if view.source_encoding not in ("utf-8-sig", "cp932"):
                    fail(relative, "json_encoding", f"Unexpected encoding: {view.source_encoding}")
                encodings[view.source_encoding] += 1
                row["json_source_encoding"] = view.source_encoding
                counts["strict_json_pass"] += 1
                family["strict_json_pass"] += 1
        except Exception as error:
            fail(relative, "recovery_or_json", f"{type(error).__name__}: {error}")
        results.append(row)
        if counts["bfbr_files"] % 200 == 0:
            print(f"Verified {counts['bfbr_files']} BFBR inputs", flush=True)

    binary_results = []
    for binary in baseline.get("binary_reference", []):
        relative = binary["path"]
        try:
            digest = file_sha256(ROOT / relative)
            unchanged = digest == binary["sha256"]
            binary_results.append({"path": relative, "sha256": digest, "unchanged": unchanged})
            if not unchanged:
                fail(relative, "binary_hash", "Binary differs from planning baseline")
        except OSError as error:
            fail(relative, "binary_read", str(error))

    expected_counts = {
        "source_files_checked": 1241,
        "source_hashes_unchanged": 1241,
        "bfbr_files": 1229,
        "strict_pass": 1097,
        "strict_adler_rejected": 132,
        "recovery_mode_pass": 1229,
        "recovered_adler": 132,
        "strict_json_pass": 560,
    }
    for key, expected in expected_counts.items():
        if counts[key] != expected:
            fail("<corpus>", key, f"Expected {expected}, observed {counts[key]}")
    if dict(encodings) != {"utf-8-sig": 360, "cp932": 200}:
        fail("<corpus>", "json_encoding_counts", f"Unexpected counts: {dict(encodings)}")

    elapsed = perf_counter() - started
    report = {
        "verified_at_utc": datetime.now(timezone.utc).isoformat(),
        "scope": "All active Data inputs; strict and recovery modes on every BFBR; strict JSON on every recovered JSON",
        "baseline": str(BASELINE),
        "baseline_sha256": file_sha256(BASELINE),
        "decoder_sha256": file_sha256(ROOT / "bfbr_decode.py"),
        "elapsed_seconds": round(elapsed, 3),
        "passed": not failures,
        "counts": dict(counts),
        "by_suffix": {suffix: dict(values) for suffix, values in sorted(by_suffix.items())},
        "json_encodings": dict(encodings),
        "strict_error_codes": dict(strict_errors),
        "binary_reference_checks": binary_results,
        "failures": failures,
        "files": results,
    }
    REPORT.parent.mkdir(parents=True, exist_ok=True)
    REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", "utf-8")
    print(json.dumps({key: report[key] for key in (
        "passed", "elapsed_seconds", "counts", "by_suffix", "json_encodings")}, indent=2))
    print(f"Saved verification report: {REPORT}")
    if failures:
        print(json.dumps(failures[:10], indent=2), file=sys.stderr)
        print(f"FAILED: {len(failures)} failures", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
