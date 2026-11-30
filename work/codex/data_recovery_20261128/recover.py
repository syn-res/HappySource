"""Recover the Happy Wars PC 1.70 Data tree and verify it against the project audit.

Run with Python -B recover.py SOURCE_DATA OUTPUT_DIRECTORY. Files in the Data
mirror keep their source names. A completed run publishes manifest.json.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import sys
from tempfile import NamedTemporaryFile

PROJECT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(PROJECT))
from bfbr_decode import decode_bfbr, decode_zres


AUDIT = PROJECT / "docs" / "EDITABILITY_AUDIT.json"
REFERENCE = "json/gimmick/gimmick_common.json"
REFERENCE_INPUT = "dd29b234ad9b2dbda3f5151bce89491e41fc6ddf80a44849889ba03fb4ad3af1"
REFERENCE_BODY = "986c76bffcbad45da4af003ecddf2806e3d19cedabf7254602101c2d48951f14"
REFERENCE_OUTPUT = "c8419501de8d41ed5c4c7256b5c011b673d6625641f99ecce14c4f7849d05949"
PRESENTATION = "json/Presentation/Presentation.zson"
PRESENTATION_OUTPUT = "20117c9318aeff219677c7623268790a9b401b428058367c0d88821e23b4a065"


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def disk_sha(path: Path) -> str:
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


def publish(path: Path, data: bytes, digest: str) -> None:
    """Write new files atomically and accept an identical file on a repeated run."""
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        with NamedTemporaryFile(dir=path.parent, delete=False) as temp:
            temp_path = Path(temp.name)
            try:
                temp.write(data)
                temp.close()
                try:
                    os.link(temp_path, path)
                except FileExistsError:
                    pass
            finally:
                temp.close()
                temp_path.unlink(missing_ok=True)
    if path.stat().st_size != len(data) or disk_sha(path) != digest:
        raise ValueError(f"Saved bytes differ at {path}")


def recover_file(source: Path, target: Path, name: str, audit: dict) -> dict:
    raw = (source / name).read_bytes()
    input_hash = sha(raw)
    if len(raw) != audit["source_bytes"] or input_hash != audit["source_sha256"]:
        raise ValueError("Input differs from the project's reference manifest")
    row = {"path": name, "source_bytes": len(raw), "source_sha256": input_hash}
    result = None
    if raw.startswith(b"BFBR"):
        known_exception = audit["decode_status"] == "adler_mismatch_only"
        result = decode_bfbr(raw, recover_adler=known_exception, return_metadata=True)
        if (result.recovered_adler != known_exception
                or result.body_sha256 != audit["body_sha256"]):
            raise ValueError("BFBR checksum evidence differs from the reference manifest")
        row["body_sha256"] = result.body_sha256
        row["status"] = "bfbr_adler_exception" if known_exception else "bfbr_verified"
        expected_size, expected_hash = audit["decoded_bytes"], audit["decoded_sha256"]
        payload = result.data
    elif raw.startswith(b"ZRES"):
        result = decode_zres(raw)
        if name != PRESENTATION:
            raise ValueError("Unexpected standalone ZRES in reference corpus")
        row["status"] = "zres_verified"
        expected_size, expected_hash = 7487, PRESENTATION_OUTPUT
        payload = result.data
    else:
        row["status"] = "copied"
        expected_size, expected_hash = len(raw), input_hash
        payload = raw

    if result is not None and result.stored_adler32 is not None:
        row["stored_adler32"] = f"{result.stored_adler32:08x}"
        row["computed_adler32"] = f"{result.computed_adler32:08x}"
        if raw.startswith(b"BFBR") and (
            row["stored_adler32"] != audit["stored_adler32"]
            or row["computed_adler32"] != audit["actual_adler32"]
        ):
            raise ValueError("Adler values differ from the reference manifest")

    payload_hash = sha(payload)
    if len(payload) != expected_size or payload_hash != expected_hash:
        raise ValueError("Recovered length or SHA-256 differs from reference")
    if name == REFERENCE and (
        input_hash, row.get("body_sha256"), len(payload), payload_hash
    ) != (REFERENCE_INPUT, REFERENCE_BODY, 71, REFERENCE_OUTPUT):
        raise ValueError("User-supplied reference check failed")
    publish(target / name, payload, payload_hash)
    row.update(output_bytes=len(payload), output_sha256=payload_hash)
    return row


def written_paths(directory: Path) -> set[str]:
    return {p.relative_to(directory).as_posix() for p in directory.rglob("*") if p.is_file()}


def recover(source: Path, package: Path) -> None:
    target = package / "Data"
    if source == target or source in package.parents or package == source or target in source.parents:
        raise ValueError("Choose an output directory separate from the input tree")
    audit_bytes = AUDIT.read_bytes()
    expected = {entry["path"].removeprefix("Data/"): entry
                for entry in json.loads(audit_bytes)["data_source_manifest"]}
    if written_paths(source) != expected.keys():
        raise ValueError("Input file list differs from the PC 1.70 reference manifest")
    for directory in source.rglob("*"):
        if directory.is_dir():
            (target / directory.relative_to(source)).mkdir(parents=True, exist_ok=True)

    rows = []
    for name, entry in sorted(expected.items(), key=lambda item: (not item[0].endswith(".bres"), item[0])):
        try:
            rows.append(recover_file(source, target, name, entry))
        except (ValueError, OSError) as error:
            raise ValueError(f"{name}: {error}") from error
        if len(rows) % 200 == 0:
            print(f"Verified {len(rows)} / {len(expected)} files on disk", flush=True)
    if written_paths(target) != expected.keys():
        raise ValueError("Output file list differs from input file list")
    manifest = {
        "source_directory": str(source),
        "output_directory": "Data",
        "reference_manifest_sha256": sha(audit_bytes),
        "files": len(rows),
        "source_bytes": sum(row["source_bytes"] for row in rows),
        "output_bytes": sum(row["output_bytes"] for row in rows),
        "counts": dict(Counter(row["status"] for row in rows)),
        "entries": sorted(rows, key=lambda row: row["path"]),
    }
    path = package / "manifest.json"
    encoded = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
    publish(path, encoded, sha(encoded))
    print(json.dumps({k: v for k, v in manifest.items() if k != "entries"}, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output_directory", type=Path)
    args = parser.parse_args()
    recover(args.source.resolve(), args.output_directory.resolve())
