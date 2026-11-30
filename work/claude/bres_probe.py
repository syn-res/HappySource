"""Dump BRES chunk trees (read-only probe)."""
import struct, sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr

def walk(buf, off, end, depth, out, limit):
    while off < end and len(out) < limit:
        if end - off < 8:
            out.append("  "*depth + f"!! {end-off} trailing bytes {buf[off:end].hex()}"); return
        tag = buf[off:off+4]; raw = struct.unpack_from("<I", buf, off+4)[0]
        cont = bool(raw & 0x80000000); size = raw & 0x7fffffff
        body = buf[off+8:off+8+size]
        if cont:
            out.append("  "*depth + f"{tag!r} [C] size={size} @{off}")
            walk(buf, off+8, off+8+size, depth+1, out, limit)
        else:
            out.append("  "*depth + f"{tag!r} size={size} @{off} {body[:48].hex()} {body[:48]!r}")
        off += 8 + size
        pad = (-off) % 4  # test alignment hypothesis lazily
    return off

for p in sys.argv[1:]:
    d = decode_bfbr((ROOT/p).read_bytes(), recover_adler=True)
    out = []
    walk(d, 0, len(d), 0, out, 60)
    print("=====", p, len(d)); print("\n".join(out))
