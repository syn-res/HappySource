"""Print (block index, owning sprite id, frame) for every action block of a movie (research; read-only)."""
import struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import as2_dis
d = as2_dis.movie(sys.argv[1])
want = set(int(x) for x in sys.argv[2:])
nb = d[8] >> 3
pos = 8 + (5 + 4 * nb + 7) // 8 + 4
idx = [0]
def walk(pos, end, owner):
    frame = 0
    while pos < end:
        cl = struct.unpack_from("<H", d, pos)[0]; code, ln = cl >> 6, cl & 63; pos += 2
        if ln == 63: ln = struct.unpack_from("<I", d, pos)[0]; pos += 4
        if code in (12, 59):
            if not want or idx[0] in want:
                extra = f" initFor={struct.unpack_from('<H', d, pos)[0]}" if code == 59 else ""
                print(f"block {idx[0]}: sprite {owner} frame {frame}{extra}")
            idx[0] += 1
        elif code == 39:
            walk(pos + 4, pos + ln, struct.unpack_from("<H", d, pos)[0])
        elif code == 1:
            frame += 1
        pos += ln
        if code == 0: return
walk(pos, len(d), 0)
