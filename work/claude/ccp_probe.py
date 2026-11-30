"""Dump .ccp collision files: block tags, sizes and leading fields."""
import struct, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent; ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres
from bfbr_decode import decode_bfbr

def load(src, name):
    for n, c, s, f, fb in bres.files(bres.parse(decode_bfbr((ROOT / src).read_bytes(), recover_adler=True))):
        if n == name: return fb[:s]

def dump(d, limit=1200):
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    fl = lambda o: struct.unpack_from("<f", d, o)[0]
    for row in range(0, min(len(d), limit), 16):
        n = min(16, len(d) - row) // 4
        print(f"{row:6d}", " ".join(f"{u(row+4*i):08x}" for i in range(n)), "|", " ".join("%.4g" % fl(row+4*i) for i in range(n)), repr(d[row:row+16])[:42])

if __name__ == "__main__":
    d = load(sys.argv[1], sys.argv[2]); print(len(d)); dump(d, int(sys.argv[3]) if len(sys.argv) > 3 else 1200)
