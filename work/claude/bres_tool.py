"""Extract a BRES container to editable files and pack it back (Claude R4 prototype).

Usage:
  python bres_tool.py extract INPUT OUTDIR   INPUT is a BFBR .bres or decoded BRES
  python bres_tool.py pack OUTDIR OUTPUT     OUTPUT is decoded BRES (BFBR encoding is R2)

OUTDIR gets manifest.json plus one file per FILE entry. Unchanged payloads pack
back to the original bytes. An edited payload gets a new PI size and fresh zero
padding to a 4-byte boundary; every other chunk is replayed from the manifest.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1]))
sys.path.insert(0, str(HERE))
import bres  # noqa: E402

FORMAT = "claude-bres-extract/1"
UNSAFE = set('<>:"/\\|?*%')


def safe_name(name: str) -> str:
    """Percent-encode characters Windows rejects; the manifest keeps the original."""
    out = "".join(f"%{ord(c):02X}" if c in UNSAFE or ord(c) < 32 else c for c in name)
    if out in (".", "..") or out.rstrip(" .") != out:
        out += "%00"
    return out


def load_bres(path: Path) -> bytes:
    data = path.read_bytes()
    if data[:4] == b"BFBR":
        from bfbr_decode import decode_bfbr
        data = decode_bfbr(data, recover_adler=True)
    return data


def extract(data: bytes, outdir: Path) -> dict:
    root = bres.parse(data)
    if [c.tag for c in root.children] != [b"INFO", b"ASET"]:
        raise bres.BresError("unsupported BRES root layout")
    info, aset = root.children
    outdir.mkdir(parents=True, exist_ok=False)
    manifest = {"format": FORMAT,
                "source_sha256": hashlib.sha256(data).hexdigest(),
                "info": info.data.hex(), "aset": []}
    used = set()
    for c in aset.children:
        if c.tag != b"FILE":
            if c.is_container:
                raise bres.BresError(f"unexpected container {c.tag!r} in ASET")
            manifest["aset"].append({"chunk": c.tag.decode("latin1"), "raw": c.data.hex()})
            continue
        name = c.prop("name")
        size = c.prop("size")
        fbs = c.find(b"FB  ")
        if name is None or size is None or len(fbs) != 1:
            raise bres.BresError("FILE entry lacks name, size, or a single FB")
        name = bres.ps_value(name)
        size = bres.pi_value(size)
        fb = fbs[0].data
        if len(fb) - size not in range(4) or any(fb[size:]):
            raise bres.BresError(f"{name}: FB is not zero padding of PI size")
        rel = safe_name(name)
        if rel.lower() in used:
            raise bres.BresError(f"{name}: duplicate output name")
        used.add(rel.lower())
        payload = fb[:size]
        (outdir / rel).write_bytes(payload)
        children = []
        for ch in c.children:
            if ch.is_container:
                raise bres.BresError(f"{name}: unexpected nested container")
            children.append("FB" if ch.tag == b"FB  " else
                            {"chunk": ch.tag.decode("latin1"), "raw": ch.data.hex()})
        manifest["aset"].append({"file": rel, "name": name, "size": size,
                                 "pad": len(fb) - size,
                                 "sha256": hashlib.sha256(payload).hexdigest(),
                                 "children": children})
    (outdir / "manifest.json").write_text(json.dumps(manifest, indent=1, ensure_ascii=False),
                                          encoding="utf-8")
    return manifest


def _size_prop(raw: bytes, size: int) -> bytes:
    key_end = raw.index(b"\0") + 1
    return raw[:key_end] + struct.pack("<i", size) + raw[key_end + 4:]


def pack(outdir: Path) -> bytes:
    manifest = json.loads((outdir / "manifest.json").read_text(encoding="utf-8"))
    if manifest.get("format") != FORMAT:
        raise bres.BresError("unknown manifest format")
    aset = []
    for item in manifest["aset"]:
        if "chunk" in item:
            aset.append(bres.Chunk(item["chunk"].encode("latin1"), bytes.fromhex(item["raw"])))
            continue
        payload = (outdir / item["file"]).read_bytes()
        changed = hashlib.sha256(payload).hexdigest() != item["sha256"]
        pad = (-len(payload)) % 4 if changed else item["pad"]
        children = []
        for ch in item["children"]:
            if ch == "FB":
                children.append(bres.Chunk(b"FB  ", payload + bytes(pad)))
                continue
            raw = bytes.fromhex(ch["raw"])
            if ch["chunk"] == "PI  " and raw.startswith(b"size\0"):
                raw = _size_prop(raw, len(payload))
            children.append(bres.Chunk(ch["chunk"].encode("latin1"), raw))
        aset.append(bres.Chunk(b"FILE", children=children))
    root = bres.Chunk(b"BRES", children=[bres.Chunk(b"INFO", bytes.fromhex(manifest["info"])),
                                         bres.Chunk(b"ASET", children=aset)])
    return bres.build(root)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["extract", "pack"])
    parser.add_argument("source", type=Path)
    parser.add_argument("target", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "extract":
            m = extract(load_bres(args.source), args.target)
            print(f"Extracted {sum('file' in i for i in m['aset'])} entries to {args.target}")
        else:
            data = pack(args.source)
            with args.target.open("xb") as f:
                f.write(data)
            print(f"Packed {len(data)} bytes to {args.target}")
        return 0
    except (OSError, ValueError) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
