"""Decode BFBR .bres resources into plain BRES for the runtime (originals are only read).

Usage: python src/tools/prepare_assets.py [DATA_RELATIVE_PATH_OR_GLOB ...]
Default: every Data/**/*.bres. Output mirrors paths under build/assets/.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr  # noqa: E402

OUT = ROOT / "build" / "assets"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("patterns", nargs="*", default=["**/*.bres"],
                        help="paths or globs relative to Data/")
    args = parser.parse_args()
    data = ROOT / "Data"
    sources = sorted({p for pat in args.patterns for p in data.glob(pat) if p.suffix == ".bres"})
    if not sources:
        print("No .bres files matched", file=sys.stderr)
        return 1
    recovered = 0
    for src in sources:
        result = decode_bfbr(src.read_bytes(), recover_adler=True, return_metadata=True)
        dst = OUT / src.relative_to(data)
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(result.data)
        recovered += result.recovered_adler
    print(f"Decoded {len(sources)} BRES files into {OUT} ({recovered} used Adler recovery)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
