"""Census of PlaceObject3 filters / blend modes / colour transforms and DefineScalingGrid in .sgfx movies."""
import struct, sys, zlib
from collections import Counter
from pathlib import Path
class Bits:
    def __init__(s, d, p): s.d, s.p, s.b = d, p, 0
    def ub(s, n):
        v = 0
        for _ in range(n):
            byte = s.d[s.p]; v = (v << 1) | ((byte >> (7 - s.b)) & 1); s.b += 1
            if s.b == 8: s.b, s.p = 0, s.p + 1
        return v
    def sb(s, n):
        v = s.ub(n); return v - (1 << n) if n and v & (1 << (n - 1)) else v
    def align(s):
        if s.b: s.b, s.p = 0, s.p + 1
def matrix(bt):
    if bt.ub(1): n = bt.ub(5); bt.ub(n); bt.ub(n)
    if bt.ub(1): n = bt.ub(5); bt.ub(n); bt.ub(n)
    n = bt.ub(5); bt.ub(n); bt.ub(n); bt.align()
def cxform(bt):
    add, mult = bt.ub(1), bt.ub(1); n = bt.ub(4)
    m = [bt.sb(n) for _ in range(4)] if mult else [256] * 4
    a = [bt.sb(n) for _ in range(4)] if add else [0] * 4
    bt.align(); return m, a
FILTERS = {0: 'dropshadow', 1: 'blur', 2: 'glow', 3: 'bevel', 4: 'gradglow', 5: 'convolution', 6: 'colormatrix', 7: 'gradbevel'}
BLENDS = {0: 'normal', 1: 'normal', 2: 'layer', 3: 'multiply', 4: 'screen', 5: 'lighten', 6: 'darken', 7: 'difference', 8: 'add', 9: 'subtract', 10: 'invert', 11: 'alpha', 12: 'erase', 13: 'overlay', 14: 'hardlight'}
c = Counter()
def walk(d, pos, end, movie):
    while pos < end:
        cl = struct.unpack_from('<H', d, pos)[0]; code, ln = cl >> 6, cl & 63; pos += 2
        if ln == 63: ln = struct.unpack_from('<I', d, pos)[0]; pos += 4
        if code == 39: walk(d, pos + 4, pos + ln, movie)
        elif code == 78: c['scalinggrid'] += 1
        elif code in (26, 70):
            bt = Bits(d, pos); f1 = d[pos]; f2 = d[pos + 1] if code == 70 else 0
            p = pos + (2 if code == 70 else 1) + 2
            if code == 70 and (f2 & 0x08 or (f2 & 0x10 and f1 & 0x08)): p = d.index(0, p) + 1  # class name
            bt = Bits(d, p)
            if f1 & 0x02: bt.p += 2
            if f1 & 0x04: matrix(bt)
            if f1 & 0x08:
                m, a = cxform(bt)
                if m[:3] != [256] * 3 or a[:3] != [0] * 3: c['cxform-colour'] += 1
                elif m[3] != 256 or a[3]: c['cxform-alpha'] += 1
            if f1 & 0x10: bt.p += 2
            if f1 & 0x20: bt.p = d.index(0, bt.p) + 1
            if f1 & 0x40: bt.p += 2
            if code == 70:
                if f2 & 0x01:
                    n = d[bt.p]; q = bt.p + 1
                    for _ in range(n):
                        fid = d[q]; c['filter-' + FILTERS.get(fid, str(fid))] += 1
                        q += 1 + {0: 23, 1: 9, 2: 15, 3: 27, 6: 80}.get(fid, 0)
                        if fid in (4, 7): k = d[q]; q += k * 5 + 19
                        if fid == 5: mx, my = d[q], d[q + 1]; q += 8 + mx * my * 4 + 5
                    bt.p = q
                if f2 & 0x02: c['blend-' + BLENDS.get(d[bt.p], str(d[bt.p]))] += 1
        pos += ln
        if code == 0: return
for p in sorted(Path(sys.argv[1]).rglob('*.sgfx')):
    if len(sys.argv) > 2 and p.stem not in sys.argv[2:]: continue
    d = p.read_bytes()
    if d[:3] in (b'CFX', b'CWS'): d = d[:8] + zlib.decompress(d[8:])
    nb = d[8] >> 3
    walk(d, 8 + (5 + 4 * nb + 7) // 8 + 4, len(d), p.stem)
for k, v in sorted(c.items()): print(f'{k:24s} {v}')
