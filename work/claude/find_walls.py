"""Find which collision set blocks a straight walk between two points (sligB castle exits).

Casts horizontal segments at a few heights against every .ccp in the stage and in listed
gimmick containers, and reports the first hit per set.
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres  # noqa: E402
import ccp  # noqa: E402
from bfbr_decode import decode_bfbr  # noqa: E402


def sets_from(path):
    out = {}
    for n, c, s, f, fb in bres.files(bres.parse(decode_bfbr((ROOT / path).read_bytes(), recover_adler=True))):
        if n.lower().endswith(".ccp"):
            tris = []
            for verts, idx in ccp.parse(fb[:s]):
                v = np.array(verts)
                tris += [v[idx[k:k + 3]] for k in range(0, len(idx), 3)]
            out[f"{Path(path).name}#{n}"] = np.array(tris)
    return out


def first_hit(tris, a, b):
    # Moller-Trumbore, vectorised over triangles; returns (t, triangle) of the nearest hit.
    d = b - a
    e1, e2 = tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0]
    p = np.cross(d, e2)
    det = np.einsum("ij,ij->i", e1, p)
    ok = np.abs(det) > 1e-6
    inv = np.where(ok, 1 / np.where(ok, det, 1), 0)
    s = a - tris[:, 0]
    u = np.einsum("ij,ij->i", s, p) * inv
    q = np.cross(s, e1)
    v = np.einsum("j,ij->i", d, q) * inv
    t = np.einsum("ij,ij->i", e2, q) * inv
    hit = ok & (u >= 0) & (v >= 0) & (u + v <= 1) & (t > 0) & (t < 1)
    if not hit.any():
        return None
    i = np.argmin(np.where(hit, t, 9))
    return float(t[i]), tris[i]


def main():
    sets = sets_from("Data/stage/mini/sligB.bres")
    for g in sys.argv[1:]:
        sets.update(sets_from(g))
    spawn = np.array([16234.0, 0, -4013])
    targets = {
        "gate (outside, ggat01_002 +600 along facing)": np.array([14367 - 550, 0, -3204 + 240]),
        "stairs start_001": np.array([16140.0, 0, -5727]),
        "stairs start_002": np.array([17420.0, 0, -2772]),
    }
    for name, tgt in targets.items():
        print(f"== spawn -> {name}")
        for h in (140, 400, 800):
            a = spawn + [0, 100 + h, 0]
            b = tgt + [0, 100 + h if "gate" in name else 700 + 60, 0]
            for sname, tris in sets.items():
                r = first_hit(tris, a, b)
                if r:
                    t, tri = r
                    p = a + (b - a) * t
                    print(f"  h{h:4d} {sname:40s} hit at t={t:.2f} ({p[0]:.0f}, {p[1]:.0f}, {p[2]:.0f})")


main()
