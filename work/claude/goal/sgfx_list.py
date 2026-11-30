"""List the entries of Scaleform .bres archives and describe each .sgfx movie header. Read-only research.
Usage: python sgfx_list.py UI_NewHUD.bres [...]   (names relative to Data/scaleform)
Extracted movies are written to work/claude/goal/sgfx/<archive>/<entry> (never into Data/)."""
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr  # noqa: E402

OUT = Path(__file__).resolve().parent / "sgfx"


def bres_entries(data):
    """BRES: docs/BRES_FORMAT.md. Returns [(name, bytes)]."""
    if data[:4] == b"BFBR":
        data = decode_bfbr(data)
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from bres_read import entries  # noqa: E402
    return entries(data)


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    for arg in sys.argv[1:]:
        raw = (ROOT / "Data" / "scaleform" / arg).read_bytes()
        for name, body in bres_entries(raw):
            line = f"{arg}#{name} {len(body)} bytes"
            if name.lower().endswith(".sgfx") or body[:3] in (b"GFX", b"CFX", b"FWS", b"CWS"):
                sig, ver, length = body[:3], body[3], struct.unpack_from("<I", body, 4)[0]
                line += f" sig={sig.decode()} ver={ver} len={length}"
                movie = body
                if sig in (b"CFX", b"CWS"):
                    movie = body[:8] + zlib.decompress(body[8:])
                dst = OUT / arg.replace(".bres", "") / name
                dst.parent.mkdir(parents=True, exist_ok=True)
                dst.write_bytes(movie)
            print(line)


if __name__ == "__main__":
    main()
