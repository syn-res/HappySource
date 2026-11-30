"""Print one decoded text resource: PATH (loose) or PATH.bres#ENTRY. Optional line range."""
import sys
from pathlib import Path
HERE = Path(__file__).resolve().parent; ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres
from bfbr_decode import decode_bfbr
sys.stdout.reconfigure(encoding="utf-8", errors="replace")
spec = sys.argv[1]; lo = int(sys.argv[2]) if len(sys.argv) > 2 else 1; hi = int(sys.argv[3]) if len(sys.argv) > 3 else 10**9
path, _, entry = spec.partition("#")
raw = decode_bfbr((ROOT / path).read_bytes(), recover_adler=True)
if entry:
    raw = next(fb[:s] for n, c, s, f, fb in bres.files(bres.parse(raw)) if n == entry)
for enc in ("utf-8-sig", "cp932"):
    try: text = raw.decode(enc); break
    except UnicodeDecodeError: pass
for i, line in enumerate(text.splitlines(), 1):
    if lo <= i <= hi: print(f"{i:5d} {line}")
