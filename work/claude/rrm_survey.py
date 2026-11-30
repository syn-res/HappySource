"""Collect .rrm samples and print header u32 fields to infer the layout."""
import sys, json, struct, re
from pathlib import Path
HERE = Path(__file__).resolve().parent; ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres
from bfbr_decode import decode_bfbr

def load(path, name=None):
    root = bres.parse(decode_bfbr((ROOT / path).read_bytes(), recover_adler=True))
    for n, c, s, f, fb in bres.files(root):
        if n.endswith(".rrm") and (name is None or n == name):
            return n, fb[:s]

def show(path, name=None):
    n, d = load(path, name)
    print(f"== {path} {n} {len(d)}B")
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    print("  hdr140:", [hex(u(o)) for o in range(140, 160, 4)])
    base = u(140)
    print("  @base-32:", [hex(u(o)) for o in range(base - 32, base, 4)])
    names = [(m.start(), m.group().decode()) for m in re.finditer(rb"[A-Za-z_][\w.:\-|]{3,}", d) if m.start() < 0x4000 or True]
    print("  strings:", names[:30])
    return d

if __name__ == "__main__":
    for arg in sys.argv[1:]:
        p, _, n = arg.partition("#")
        show(p, n or None)
