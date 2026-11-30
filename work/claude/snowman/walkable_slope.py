"""How steep are the collision faces the designers meant characters to walk on? (research)
For every navmesh triangle (the authored walkable surface) find the _Chit / _Chit_fort faces directly under its
centroid (within 40 units vertically) and record their |normal.y|. Prints the distribution and the steepest cases.
Usage: walkable_slope.py [export_dir]"""
import math
import sys
from collections import defaultdict
from pathlib import Path

exp = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent / 'export'


def obj(path):
    v, f = [], []
    for line in path.read_text().splitlines():
        p = line.split()
        if not p: continue
        if p[0] == 'v': v.append(tuple(map(float, p[1:4])))
        elif p[0] == 'f': f.append(tuple(int(x.split('/')[0]) - 1 for x in p[1:4]))
    return [(v[a], v[b], v[c]) for a, b, c in f]


def normal_y(t):
    a, b, c = t
    ux, uy, uz = [b[k] - a[k] for k in range(3)]; vx, vy, vz = [c[k] - a[k] for k in range(3)]
    nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
    l = math.sqrt(nx * nx + ny * ny + nz * nz)
    return abs(ny) / l if l else 1.0


def y_at(t, x, z):  # height of the triangle's plane at (x, z) if (x, z) is inside its XZ projection
    (x1, y1, z1), (x2, y2, z2), (x3, y3, z3) = t
    d = (z2 - z3) * (x1 - x3) + (x3 - x2) * (z1 - z3)
    if abs(d) < 1e-9: return None
    l1 = ((z2 - z3) * (x - x3) + (x3 - x2) * (z - z3)) / d
    l2 = ((z3 - z1) * (x - x3) + (x1 - x3) * (z - z3)) / d
    l3 = 1 - l1 - l2
    if min(l1, l2, l3) < -1e-4: return None
    return l1 * y1 + l2 * y2 + l3 * y3


coll = []
for name in sorted(exp.glob('models/*_Chit*.ccp.obj')):
    coll += [(t, name.stem) for t in obj(name)]
grid = defaultdict(list)
for i, (t, _) in enumerate(coll):
    xs = [p[0] for p in t]; zs = [p[2] for p in t]
    for gx in range(int(min(xs) // 256), int(max(xs) // 256) + 1):
        for gz in range(int(min(zs) // 256), int(max(zs) // 256) + 1):
            grid[(gx, gz)].append(i)
nav = [t for n in exp.glob('models/navi*.spd.obj') for t in obj(n)]
under = []
for t in nav:
    cx, cy, cz = [sum(p[k] for p in t) / 3 for k in range(3)]
    best = None
    for i in grid[(int(cx // 256), int(cz // 256))]:
        y = y_at(coll[i][0], cx, cz)
        if y is not None and abs(y - cy) <= 40 and (best is None or abs(y - cy) < abs(best[0] - cy)):
            best = (y, i)
    if best: under.append((normal_y(coll[best[1]][0]), (round(cx), round(cy), round(cz)), coll[best[1]][1]))
under.sort()
print(f'navmesh triangles {len(nav)}, with a collision face under them {len(under)}')
for lim in (0.5, 0.55, 0.6, 0.65, 0.7, 0.8):
    n = sum(1 for u in under if u[0] < lim)
    print(f'  under walkable navmesh with |n.y| < {lim}: {n} ({n * 100 / max(1, len(under)):.1f}%)')
print('steepest walkable-navmesh faces:')
for u in under[:15]: print(f'  |n.y| {u[0]:.3f} ({math.degrees(math.acos(u[0])):.1f} deg) at {u[1]} {u[2]}')

# navmesh triangles with no collision face within 40: how far is the nearest face vertically, and where
gaps = []
for t in nav:
    cx, cy, cz = [sum(p[k] for p in t) / 3 for k in range(3)]
    ys = [y for i in grid[(int(cx // 256), int(cz // 256))] if (y := y_at(coll[i][0], cx, cz)) is not None]
    if any(abs(y - cy) <= 40 for y in ys): continue
    below = [cy - y for y in ys if y < cy]
    above = [y - cy for y in ys if y > cy]
    gaps.append((min(below) if below else None, min(above) if above else None, (round(cx), round(cy), round(cz))))
print(f'navmesh triangles without a face within 40: {len(gaps)}')
nb = [g for g in gaps if g[0] is None]
print(f'  no collision face below at all (a hole): {len(nb)}')
for lo, hi in ((40, 100), (100, 300), (300, 1e9)):
    print(f'  nearest face below {lo}..{hi}: {sum(1 for g in gaps if g[0] is not None and lo < g[0] <= hi)}')
print('  sample holes:', [g[2] for g in nb[:8]])
