"""Dump every action block of a movie (full disassembly) to OUTDIR/block_NNN.txt (research; read-only)."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import as2_dis
d = as2_dis.movie(sys.argv[1])
out_dir = Path(sys.argv[2]); out_dir.mkdir(parents=True, exist_ok=True)
for i, b in enumerate(as2_dis.action_blocks(d)):
    out = []
    as2_dis.disasm(b, 0, len(b), [], "", out, None)
    (out_dir / f"block_{i:03d}.txt").write_text("\n".join(out), encoding="utf-8")
