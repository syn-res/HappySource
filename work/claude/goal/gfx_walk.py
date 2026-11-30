"""Structural walk of Happy Wars .gfx effect files (GFX effect tool). Read-only research.

Hypothesis: 0x28-byte header (version 1, magic 0x01328dd7, file size, counts...), then records
{u32 size (incl. this field), u32 type, u32 original address, payload} until the file ends; pointer fields hold
other records' original addresses. Usage: python gfx_walk.py DIR [file]
"""
import struct
import sys
from collections import Counter, defaultdict
from pathlib import Path

HEADER = 0x28


def walk(d):
    recs, o = [], HEADER
    while o + 12 <= len(d):
        size, typ, addr = struct.unpack_from("<III", d, o)
        if size < 12 or o + size > len(d):
            return recs, o
        recs.append((o, size, typ, addr))
        o += size
    return recs, o


def main():
    files = sorted(Path(sys.argv[1]).glob("*.gfx"))
    ok, types, sizes, ptr_hits = 0, Counter(), defaultdict(Counter), Counter()
    for f in files:
        d = f.read_bytes()
        recs, end = walk(d)
        if end == len(d):
            ok += 1
        addrs = {a for _, _, _, a in recs}
        for o, size, typ, addr in recs:
            types[typ] += 1
            sizes[typ][size] += 1
            for k in range(o + 12, o + size - 3, 4):
                if struct.unpack_from("<I", d, k)[0] in addrs:
                    ptr_hits[typ] += 1
        if len(sys.argv) > 2 and f.name == sys.argv[2]:
            for o, size, typ, addr in recs:
                body = d[o + 12:o + size]
                words = [struct.unpack_from("<I", body, i)[0] for i in range(0, len(body) - 3, 4)][:14]
                print(f"  @{o:#06x} type={typ:3d} size={size:4d} addr={addr:#x}",
                      " ".join(("*" if w in addrs else "") + f"{w:x}" for w in words))
    print(f"{ok}/{len(files)} files tile exactly")
    for typ, n in sorted(types.items()):
        print(f"type {typ:3d}: {n:5d} records, sizes {dict(sizes[typ].most_common(4))}, pointer fields {ptr_hits[typ]}")


if __name__ == "__main__":
    main()
