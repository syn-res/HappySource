"""Search decoded game text (loose .json/.nut and those embedded in BRES) for a regex.

Usage: python grep_data.py REGEX [--context N] [--max M] [--files-only]
Originals are only read; decoding happens in memory.
"""
import argparse
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres  # noqa: E402
from bfbr_decode import decode_bfbr  # noqa: E402


def texts():
    for p in sorted((ROOT / "Data").rglob("*")):
        if p.suffix.lower() in (".json", ".nut"):
            yield p.relative_to(ROOT).as_posix(), decode_bfbr(p.read_bytes(), recover_adler=True)
        elif p.suffix.lower() == ".bres":
            raw = decode_bfbr(p.read_bytes(), recover_adler=True)
            if b".json" not in raw and b".nut" not in raw:
                continue
            for n, c, s, f, fb in bres.files(bres.parse(raw)):
                if n.lower().endswith((".json", ".nut")):
                    yield f"{p.relative_to(ROOT).as_posix()}#{n}", fb[:s]


def decode(b: bytes) -> str:
    for enc in ("utf-8-sig", "cp932"):
        try:
            return b.decode(enc)
        except UnicodeDecodeError:
            pass
    return b.decode("latin1")


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("regex")
    ap.add_argument("--context", type=int, default=0)
    ap.add_argument("--max", type=int, default=60)
    ap.add_argument("--files-only", action="store_true")
    a = ap.parse_args()
    rx = re.compile(a.regex, re.I)
    shown = 0
    for name, data in texts():
        lines = decode(data).splitlines()
        hits = [i for i, l in enumerate(lines) if rx.search(l)]
        if not hits:
            continue
        if a.files_only:
            print(f"{name}: {len(hits)} hits")
            continue
        for i in hits:
            lo, hi = max(0, i - a.context), min(len(lines), i + a.context + 1)
            print(f"{name}:{i + 1}: " + " | ".join(l.strip() for l in lines[lo:hi])[:300])
            shown += 1
            if shown >= a.max:
                return


main()
