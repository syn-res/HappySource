"""Recover native Squirrel constant bindings from HappyWars.exe (read-only).

Looks for each constant-name string, then for 32-bit pointers to it in the image, and prints the neighbouring
dwords (a {name*, value} record table is the usual binding layout). Usage: python sq_consts.py NAME...
"""
import struct
import sys
from pathlib import Path

EXE = Path(__file__).resolve().parents[3] / "HappyWars.exe"


def sections(data):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = struct.unpack_from("<H", data, pe + 20)[0]
    base = struct.unpack_from("<I", data, pe + 24 + 28)[0]
    out = []
    for i in range(nsec):
        o = pe + 24 + opt + 40 * i
        name = data[o:o + 8].rstrip(b"\0").decode("latin1")
        vsize, va, rsize, raw = struct.unpack_from("<IIII", data, o + 8)
        out.append((name, va, vsize, raw, rsize))
    return base, out


def off_to_va(base, secs, off):
    for _, va, _, raw, rsize in secs:
        if raw <= off < raw + rsize:
            return base + va + off - raw
    return None


def va_to_off(base, secs, v):
    for _, va, vsize, raw, rsize in secs:
        if base + va <= v < base + va + max(vsize, rsize):
            return raw + v - base - va
    return None


def main(names):
    data = EXE.read_bytes()
    base, secs = sections(data)
    for name in names:
        needle = name.encode() + b"\0"
        pos = data.find(needle)
        hits = []
        while pos >= 0:
            if data[pos - 1] == 0:  # whole string
                hits.append(pos)
            pos = data.find(needle, pos + 1)
        for h in hits:
            va = off_to_va(base, secs, h)
            refs = [i for i in range(0, len(data) - 3, 1) if data[i:i + 4] == struct.pack("<I", va)] if va else []
            print(f"{name}: str@{h:#x} va={va:#x} refs={len(refs)}")
            for r in refs[:4]:
                words = struct.unpack_from("<8I", data, r - 8)
                print("   ", f"ref@{r:#x}", " ".join(f"{w:08x}" for w in words))


if __name__ == "__main__":
    main(sys.argv[1:])
