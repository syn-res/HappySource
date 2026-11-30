"""Estimate a run clip's intended ground speed from foot contact (no game constants used).

Skins cbod000 through a clip on the CPU. During ground contact the lowest vertices move
backward relative to the root at the speed the character should travel. Reports units
per animation frame; converting to per second needs the playback rate (unverified).
Usage: python stride_speed.py CLIP.rra [CLIP2.rra ...]
"""
import math
import struct
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres  # noqa: E402
import rra  # noqa: E402
import rrm  # noqa: E402
from bfbr_decode import decode_bfbr  # noqa: E402


def quat_mat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0],
                     [2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0],
                     [2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0],
                     [0, 0, 0, 1]])  # row-vector convention, matches DirectXMath


def trs(t, q, s):
    m = np.diag([s[0], s[1], s[2], 1.0]) @ quat_mat(q)
    m[3, :3] = t[:3]
    return m


def sample(keys, f, rot):
    if not keys:
        return None
    if f <= keys[0][0] or len(keys) == 1:
        return np.array(keys[0][1])
    if f >= keys[-1][0]:
        return np.array(keys[-1][1])
    for (f0, a), (f1, b) in zip(keys, keys[1:]):
        if f0 <= f <= f1:
            t = (f - f0) / (f1 - f0)
            a, b = np.array(a), np.array(b)
            if rot:
                if np.dot(a, b) < 0:
                    b = -b
                v = a * (1 - t) + b * t  # nlerp is enough for sampling
                return v / np.linalg.norm(v)
            return a * (1 - t) + b * t


def main():
    body_raw = decode_bfbr((ROOT / "Data/character/cbod.bres").read_bytes(), recover_adler=True)
    d = next(fb[:s] for n, c, s, f, fb in bres.files(bres.parse(body_raw)) if n == "cbod000.rrm")
    model = rrm.parse(d)
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    m, sk = u(0x8C), u(0xAC)
    joints = []
    for i in range(u(m + 0x8C)):
        b = sk + 224 * i
        f = struct.unpack_from("<12f", d, b + 128)
        joints.append((d[b:b + 128].split(b"\0")[0].decode(), f[0:3], f[4:8], f[8:11],
                       struct.unpack_from("<i", d, b + 176)[0]))
    n = len(model.positions)
    w = np.frombuffer(model.streams["weights"], np.float32).reshape(n, 4)
    ids = np.frombuffer(model.streams["bones"], np.uint8).reshape(n, 4)
    pal = struct.unpack_from("<24i", d, m + u(m + 0x90) + 16)
    pos = np.c_[np.array(model.positions), np.ones(n)]

    def world(track_map, frame):
        out = [None] * len(joints)

        def solve(j):
            if out[j] is not None:
                return out[j]
            name, t, q, s, parent = joints[j]
            tr = track_map.get(name)
            if tr:
                t = sample(tr.channels[0], frame, False) if tr.channels[0] else t
                q = sample(tr.channels[1], frame, True) if tr.channels[1] else q
                s = sample(tr.channels[2], frame, False) if tr.channels[2] else s
            mtx = trs(t, q, s)
            if parent >= 0:
                mtx = mtx @ solve(parent)
            out[j] = mtx
            return mtx

        return [solve(j) for j in range(len(joints))]

    bind_inv = [np.linalg.inv(x) for x in world({}, 0)]
    motion = bres.parse(decode_bfbr((ROOT / "Data/motion/player.bres").read_bytes(), recover_adler=True))
    clips = {n: fb[:s] for n, c, s, f, fb in bres.files(motion)}
    for name in sys.argv[1:]:
        clip = rra.parse(clips[name])
        tmap = {t.name: t for t in clip.tracks}
        # Per-foot vertex groups: dominant joint LeftLeg/RightLeg, lowest quarter in bind pose.
        names = [j[0] for j in joints]
        dom = np.array([pal[ids[v, np.argmax(w[v])]] if ids[v, np.argmax(w[v])] < 24 else -1 for v in range(n)])
        feet = {}
        for side in ("LeftLeg", "RightLeg"):
            grp = np.where(dom == names.index(side))[0]
            ys = pos[grp, 1]
            feet[side] = grp[ys <= np.quantile(ys, 0.25)]
        track = {s: [] for s in feet}
        lows, root = [], []
        for fr in range(clip.frames):
            W = world(tmap, fr)
            skin = np.stack([bind_inv[j] @ W[j] for j in range(len(joints))])
            jidx = np.array([[pal[i] if i < 24 else 0 for i in row] for row in ids])  # 255 = unused (weight 0)
            p = np.zeros((n, 4))
            for k in range(4):
                p += w[:, k:k + 1] * np.einsum("ni,nij->nj", pos, skin[jidx[:, k]])
            for s, grp in feet.items():
                track[s].append(p[grp, :3].mean(axis=0))
            low = np.argsort(p[:, 1])[:12]  # contact patch: lowest vertices this frame
            lows.append((p[low, 1].mean(), p[low, 0].mean(), p[low, 2].mean()))
            root.append(W[0][3, :3].copy())
        lows = np.array(lows)
        floor = lows[:, 0].min()
        speeds = []
        for f in range(1, len(lows)):
            if lows[f, 0] < floor + 2 and lows[f - 1, 0] < floor + 2:  # foot on the ground both frames
                speeds.append(math.hypot(lows[f, 1] - lows[f - 1, 1], lows[f, 2] - lows[f - 1, 2]))
        root = np.array(root)
        drift = np.linalg.norm(root[-1][[0, 2]] - root[0][[0, 2]])
        med = float(np.median(speeds)) if speeds else float("nan")
        per_foot = []
        for s, pts in track.items():
            pts = np.array(pts)
            floor_s = pts[:, 1].min()
            sp = [math.hypot(*(pts[f, [0, 2]] - pts[f - 1, [0, 2]])) for f in range(1, len(pts))
                  if pts[f, 1] < floor_s + 3 and pts[f - 1, 1] < floor_s + 3]
            per_foot.append(f"{s} {np.median(sp):.2f} ({len(sp)} samples)" if sp else f"{s} n/a")
        print(f"{name}: {clip.frames} frames | lowest-vertex slip {med:.2f} u/frame ({len(speeds)}) | "
              f"per-foot stance slip: {'; '.join(per_foot)} | root drift {drift:.1f}")


main()
