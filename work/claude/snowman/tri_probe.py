"""List collision triangles of a Snowman layer inside a box (research). Usage: tri_probe.py LAYER x0 x1 y0 y1 z0 z1"""
import sys, math
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ccp
layer, *box = sys.argv[1:]
x0, x1, y0, y1, z0, z1 = map(float, box)
d = (Path(__file__).parent / 'export' / 'files' / f'sligB_{layer}.ccp').read_bytes()
out = []
for mi, (verts, idx) in enumerate(ccp.parse(d)):
    for i in range(0, len(idx) - 2, 3):
        a, b, c = verts[idx[i]], verts[idx[i + 1]], verts[idx[i + 2]]
        cx, cy, cz = [(a[k] + b[k] + c[k]) / 3 for k in range(3)]
        if not (x0 <= cx <= x1 and y0 <= cy <= y1 and z0 <= cz <= z1): continue
        ux, uy, uz = [b[k] - a[k] for k in range(3)]; vx, vy, vz = [c[k] - a[k] for k in range(3)]
        nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
        l = math.sqrt(nx * nx + ny * ny + nz * nz) or 1
        ys = [p[1] for p in (a, b, c)]
        out.append((mi, round(cx), round(cy), round(cz), round(min(ys)), round(max(ys)), round(ny / l, 2), round(l / 2)))
print(len(out), 'triangles')
for o in sorted(out, key=lambda o: o[6])[:40]: print('mesh %d centre (%d,%d,%d) y %d..%d ny %.2f area %d' % o)
