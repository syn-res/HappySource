"""Which collision triangles does a segment cross? (research) Usage: seg_probe.py x0 y0 z0 x1 y1 z1"""
import math, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ccp
a0 = list(map(float, sys.argv[1:4])); a1 = list(map(float, sys.argv[4:7]))
d = [a1[k] - a0[k] for k in range(3)]
for layer in ('Chit', 'Chit_fort', 'Dhit', 'Ehit'):
    data = (Path(__file__).parent / 'export' / 'files' / f'sligB_{layer}.ccp').read_bytes()
    for mi, (v, idx) in enumerate(ccp.parse(data)):
        for i in range(0, len(idx) - 2, 3):
            A, B, C = v[idx[i]], v[idx[i + 1]], v[idx[i + 2]]
            e1 = [B[k] - A[k] for k in range(3)]; e2 = [C[k] - A[k] for k in range(3)]
            p = [d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]]
            det = sum(e1[k] * p[k] for k in range(3))
            if abs(det) < 1e-9: continue
            s = [a0[k] - A[k] for k in range(3)]
            u = sum(s[k] * p[k] for k in range(3)) / det
            if u < 0 or u > 1: continue
            q = [s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]]
            vv = sum(d[k] * q[k] for k in range(3)) / det
            if vv < 0 or u + vv > 1: continue
            t = sum(e2[k] * q[k] for k in range(3)) / det
            if 0 <= t <= 1:
                n = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
                l = math.sqrt(sum(x * x for x in n))
                ys = [A[1], B[1], C[1]]
                print(f'{layer} mesh {mi}: t {t:.2f} ny {n[1] / l:+.2f} y {min(ys):.0f}..{max(ys):.0f} verts {[tuple(round(c) for c in P) for P in (A, B, C)]}')
