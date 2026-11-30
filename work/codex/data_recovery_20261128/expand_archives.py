"""Extract the BRES containers from a recovered Data tree and verify each rebuild.

Run this script in the Happy Wars project. Its optional positional argument is
the package directory containing Data. Each archive gets a same-named directory
in BRES-members, with its original names and chunk metadata in manifest.json.
Rerunning checks existing extractions and resumes at missing archives.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

PACKAGE = Path(__file__).resolve().parent
PROJECT = PACKAGE.parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(PROJECT / "work" / "claude"))
import bres_tool


def check_archive(directory: Path, data: bytes) -> dict:
    manifest_path = directory / "manifest.json"
    manifest_bytes = manifest_path.read_bytes()
    manifest = json.loads(manifest_bytes)
    members = [item for item in manifest["aset"] if "file" in item]
    paths = {manifest_path.name}
    for item in members:
        name = item["file"]
        member = directory / name
        if Path(name).name != name or member.resolve().parent != directory.resolve():
            raise ValueError(f"Unexpected member path in {manifest_path}: {name!r}")
        if name in paths:
            raise ValueError(f"Duplicate member in {manifest_path}: {name!r}")
        paths.add(name)
    if paths != {path.name for path in directory.iterdir()}:
        raise ValueError(f"Directory contents differ from {manifest_path}")

    # pack() reopens the manifest and every extracted member from disk.
    if bres_tool.pack(directory) != data:
        raise ValueError(f"Rebuilt BRES differs from its recovered source: {directory}")
    digest = hashlib.sha256(data).hexdigest()
    if digest != manifest["source_sha256"]:
        raise ValueError(f"Archive digest mismatch in {manifest_path}")
    return {
        "archive_sha256": digest,
        "archive_bytes": len(data),
        "members": len(members),
        "member_bytes": sum(item["size"] for item in members),
        "manifest_bytes": len(manifest_bytes),
        "manifest_sha256": hashlib.sha256(manifest_bytes).hexdigest(),
    }


def expand_archive(source: Path, target: Path) -> dict:
    data = source.read_bytes()
    if data[:4] != b"BRES":
        raise ValueError(f"Expected a decoded BRES archive: {source}")
    if target.exists():
        return check_archive(target, data)

    # Publish each directory only after the files inside can recreate the archive.
    target.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".extract-", dir=target.parent) as scratch:
        members = Path(scratch) / "members"
        bres_tool.extract(data, members)
        record = check_archive(members, data)
        members.rename(target)
    return record


def expand(package: Path) -> None:
    source_root = package / "Data"
    destination = package / "BRES-members"
    archives = sorted(source_root.rglob("*.bres"))
    if not archives:
        raise ValueError(f"No .bres files found in {source_root}")
    records = []
    for index, archive in enumerate(archives, start=1):
        target = destination / archive.relative_to(source_root)
        record = expand_archive(archive, target)
        records.append({
            "archive": archive.relative_to(package).as_posix(),
            "manifest": (target / "manifest.json").relative_to(package).as_posix(),
            **record,
        })
        if index % 50 == 0 or index == len(archives):
            print(f"Verified {index}/{len(archives)} archives", flush=True)

    output = {
        "verification": "Each archive rebuilt from on-disk members and compared byte for byte.",
        "totals": {"archives": len(records), **{
            field: sum(record[field] for record in records)
            for field in ("archive_bytes", "members", "member_bytes", "manifest_bytes")
        }},
        "archives": records,
    }
    with TemporaryDirectory(prefix=".manifest-", dir=destination) as scratch:
        staged = Path(scratch) / "archive_manifest.json"
        staged.write_text(json.dumps(output, indent=2) + "\n", encoding="utf-8")
        staged.replace(package / "archive_manifest.json")
    print(json.dumps(output["totals"]), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, nargs="?", default=PACKAGE)
    expand(parser.parse_args().package.resolve())
