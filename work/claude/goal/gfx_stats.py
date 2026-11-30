"""Per composite type and field index: which leaf type it points to and the value range across all 255 effects.
Read-only research for docs/GFX_FORMAT.md (semantics are inferred from distributions, not proven)."""
import struct
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from gfx_walk import walk  # noqa: E402

FX = Path(__file__).resolve().parent / "fx"
stats = defaultdict(lambda: defaultdict(list))  # (type, size) -> field -> [(leafType, value)]
for f in sorted(FX.glob("*.gfx")):
    d = f.read_bytes()
    end = struct.unpack_from("<I", d, 36)[0]
    recs, _ = walk(d[:end])
    by_addr = {a: (o, s, t) for o, s, t, a in recs}
    for o, s, t, a in recs:
        if s < 28:
            continue  # leaves
        n = struct.unpack_from("<I", d, o + 12)[0]
        for k in range(min(n, (s - 16) // 4)):
            ptr = struct.unpack_from("<I", d, o + 16 + 4 * k)[0]
            if ptr not in by_addr:
                continue
            lo, ls, lt = by_addr[ptr]
            if ls == 16:  # int (2) / float (3) leaf
                raw = d[lo + 12:lo + 16]
                v = struct.unpack("<f", raw)[0] if lt == 3 else struct.unpack("<i", raw)[0]
                stats[(t, s)][k].append((lt, v))
            elif ls == 24:  # vec leaf (type 0)
                stats[(t, s)][k].append((lt, struct.unpack_from("<3f", d, lo + 12)))
            else:
                stats[(t, s)][k].append((lt, f"node{ls}"))
for (t, s), fields in sorted(stats.items()):
    print(f"== composite type {t} size {s}")
    for k, vals in sorted(fields.items()):
        kinds = sorted({v[0] for v in vals})
        nums = [v[1] for v in vals if isinstance(v[1], (int, float))]
        desc = f"{min(nums):g}..{max(nums):g} ({len(set(nums))} distinct)" if nums else str(vals[0][1])[:40]
        print(f"   field {k:2d}: leaf types {kinds} {desc}  n={len(vals)}")
