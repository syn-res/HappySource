"""Respawn placement (original x86, Unicorn). Stubs named per case: F07710 (engine RNG, returns scripted values),
33FBD0 (terrain ray, scripted hit), sin/cos CRT (1109320A / 110944E9) run as original code."""
import math, struct
import nx
from unicorn import x86_const as ux
m, image = nx.machine()
cases = []
F = lambda v: struct.unpack('<I', struct.pack('<f', v))[0]
def st0():  # x87 ST(0) after a routine returning a float (Unicorn exposes physical registers)
    top = (m.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11) & 7   # physical register holding ST(0)
    mant, ex = m.uc.reg_read(getattr(ux, f'UC_X86_REG_FP{top}'))
    if mant == 0: return 0.0
    v = mant * 2.0 ** ((ex & 0x7FFF) - 16383 - 63)
    return -v if ex & 0x8000 else v
# 1. random helpers
for raw in (0, 1, 0x3FFFF, 0x7FFFF, 0xFFFFF, 0x12345678):
    m.stubs = {0xf07710: lambda x, r=raw: x.ret(r)}
    m.run(0x712b70, allowed=nx.WHOLE); a = float(st0())
    m.run(0x712ba0, allowed=nx.WHOLE); b = float(st0())
    assert abs(a - (raw & 0x7FFFF) / 524287) < 1e-6 and abs(b - ((raw & 0xFFFFF) / 524287 - 1)) < 1e-6, (raw, a, b)
    cases.append(dict(name='712B70 / 712BA0 random', rng=raw, unit=a, signed=b))
# 2. area shape type A74390 (type +0x40, option +0x5C)
o = m.owner
for typ, opt, want in ((1, 0, 1), (1, 3, 2), (2, 0, 0), (5, 0, 4), (3, 0, 5), (0, 0, 5)):
    m.uc.mem_write(o, b'\0' * 0x80); m.put(o + 0x40, typ); m.put(o + 0x5c, opt); m.stubs = {}
    r = m.run(0xa74390, ecx=o, allowed=nx.WHOLE)
    assert r == want, (typ, opt, r); cases.append(dict(name='A74390 area shape', type=typ, option=opt, shape=r))
# 3. circle accessor A745B0 on sligB StageSetTable area_ gfmo_002 (and an attached variant)
for attach, offy in ((0, 0.0), (1, 37.5)):
    L, T_, R, B = -174.99999999999636, -1849.9999999999963, 675.3936767578161, -999.6063232421839
    m.uc.mem_write(o, b'\0' * 0x80)
    for off, v in ((0x44, L), (0x48, T_), (0x4c, R), (0x50, B), (0x60, offy)): m.f32(o + off, v)
    m.put(o + 0x58, attach); out = m.record
    m.run(0xa745b0, args=[out], ecx=o, allowed=nx.WHOLE)
    got = [m.f(out + 4 * i) for i in range(4)]
    want = [(L + R) / 2, offy if attach else 0.0, (T_ + B) / 2, abs(R - L) / 2]
    assert all(abs(g - w) < 1e-2 for g, w in zip(got, want)), (got, want)
    cases.append(dict(name='A745B0 circle centre / radius', attach=attach, result=got))
# 4. circle sampling loop 713259..7134CE (fragment in 712BD0's frame)
fr = m.frame
def setup(cx, cz, R, monY):
    m.uc.mem_write(fr - 0x200, b'\0' * 0x220)
    m.f32(fr - 0x98, 100.0); m.f32(fr - 0x9c, 200.0); m.f32(fr - 0xbc, 1000.0)
    m.f32(fr - 0xa4, cx); m.f32(fr - 0xa0, cz); m.f32(fr - 0xa8, R - 100.0); m.f32(fr - 0x30, monY)
    m.put(fr - 0x94, 0); m.put(fr + 0x14, m.record + 0x400)
for rngs, hits, label in (
        ([0x7FFFF, 0x80000], [(True, 120.0)], 'first ray hits ground'),
        ([0, 0xC0000], [(True, 120.0)], 'r = 100 minimum'),
        ([0x40000, 0x40000, 0x40000, 0x40000], [(True, 500.0), (True, 230.0)], "too-high hit retried"),
        ([0x40000] * 6, [(False, 0), (False, 0), (False, 0)], 'three misses -> ray start')):
    cx, cz, R, monY = 250.0, -1425.0, 425.0, 250.0
    setup(cx, cz, R, monY)
    rq, hq, rays = list(rngs), list(hits), []
    def ray(x):
        sp = x.uc.reg_read(ux.UC_X86_REG_ESP)
        a, b = x.u32(sp + 4), x.u32(sp + 8)
        start = [x.f(a + 4 * i) for i in range(3)]; end = [x.f(b + 4 * i) for i in range(3)]
        rays.append((start, end, x.u32(sp + 12)))
        ok, y = hq.pop(0)
        if ok: x.f32(b + 4, y)
        x.ret(1 if ok else 0)
    m.stubs = {0xf07710: lambda x: x.ret(rq.pop(0)), 0x33fbd0: ray}
    m.run(0x713259, allowed=nx.WHOLE, stops=[0x7134ce], fragment=True)
    res = [m.f(m.record + 0x400 + 4 * i) for i in range(3)]
    # independent formula
    u = (rngs[0] & 0x7FFFF) / 524287; s = (rngs[1] & 0xFFFFF) / 524287 - 1
    r, th = u * (R - 100) + 100, s * math.pi
    x0, z0 = cx + r * math.sin(th), cz + r * math.cos(th)
    for st, en, filt in rays:
        assert filt == 0x3C00 and abs(st[1] - (monY + 1000)) < 1e-3 and abs(en[1] - (monY - 200)) < 1e-3, rays
    s0, e0, _ = rays[0]
    assert abs(s0[0] - x0) < 0.05 and abs(s0[2] - z0) < 0.05, (s0, x0, z0)
    if label == 'three misses -> ray start':
        assert len(rays) == 3 and abs(res[1] - (monY + 1000)) < 1e-3, (rays, res)
    elif label == "too-high hit retried":
        assert len(rays) == 2 and abs(res[1] - 230.0) < 1e-3, (rays, res)
    else:
        assert len(rays) == 1 and abs(res[0] - x0) < 0.05 and abs(res[2] - z0) < 0.05 and abs(res[1] - 120) < 1e-3, res
    cases.append(dict(name='713259 circle respawn sample', case=label, rays=len(rays), result=res,
                      first_ray_start=s0, radius=r, angle=th))
nx.save('check_respawn_area', cases, image)

# 5. Box branch 712F1D..7134CE (castle areas, type 2): A74430 accessor, 712BA0 sampling, rotation, 3 tries.
#    sligB gcmoB_001 area values from StageSetTable.json.
import json
area = next(a for a in json.load(open(nx.HERE / 'output' / 'respawn_areas.json'))
            if a['stage'] == 'sligB_stage_set_table.json' and a['tag'] == 'gcmoB_001')
cases_box = []
for rngs, hits, label in (([0x80000, 0x80000], [(True, 150.0)], 'centre sample'),
                          ([0xFFFFF, 0x0], [(True, 150.0)], 'corner sample'),
                          ([0xC0000, 0x40000, 0x40000, 0x40000], [(True, 1000.0), (True, 150.0)], 'too-high hit retried')):
    ar = m.owner
    m.uc.mem_write(ar, b'\0' * 0x80)
    m.put(ar + 0x40, 2)
    for off, k in ((0x44, 'left'), (0x48, 'top'), (0x4c, 'right'), (0x50, 'bottom'), (0x54, 'rotation')):
        m.f32(ar + off, float(area[k]))
    m.uc.mem_write(fr - 0x200, b'\0' * 0x220)
    monY = 100.0
    m.put(fr - 0x24, ar); m.f32(fr - 0x30, monY); m.put(fr + 0x14, m.record + 0x400); m.byte(fr + 0x1c, 0)
    rq, hq, rays = list(rngs), list(hits), []
    def ray(x):
        sp = x.uc.reg_read(ux.UC_X86_REG_ESP)
        a, b = x.u32(sp + 4), x.u32(sp + 8)
        rays.append(([x.f(a + 4 * i) for i in range(3)], [x.f(b + 4 * i) for i in range(3)], x.u32(sp + 12)))
        ok, y = hq.pop(0)
        if ok: x.f32(b + 4, y)
        x.ret(1 if ok else 0)
    m.stubs = {0xf07710: lambda x: x.ret(rq.pop(0)), 0x33fbd0: ray}
    m.run(0x712f1d, allowed=nx.WHOLE, stops=[0x7134ce], fragment=True)
    res = [m.f(m.record + 0x400 + 4 * i) for i in range(3)]
    L, T_, R, B, rot = (float(area[k]) for k in ('left', 'top', 'right', 'bottom', 'rotation'))
    cx, cz, hx, hz = (L + R) / 2, (T_ + B) / 2, abs(R - L) / 2, abs(B - T_) / 2
    a1 = (rngs[0] & 0xFFFFF) / 524287 - 1; a2 = (rngs[1] & 0xFFFFF) / 524287 - 1
    s0, e0, filt = rays[0]
    assert filt == 0x3C00 and abs(s0[1] - (monY + 1000)) < 1e-3 and abs(e0[1] - (monY - 700)) < 1e-3, rays
    lx, lz = hx * a1, hz * a2
    # recovered: point - centre is the local offset rotated by the area angle; check its length is preserved
    d = math.hypot(s0[0] - cx, s0[2] - cz)
    assert abs(d - math.hypot(lx, lz)) < 0.5, (d, lx, lz, s0)
    if label == 'too-high hit retried':
        assert len(rays) == 2 and abs(res[1] - 150) < 1e-3, (rays, res)
    else:
        assert len(rays) == 1 and abs(res[1] - 150) < 1e-3, res
    cases_box.append(dict(name='712F1D castle box respawn sample', case=label, area=area['tag'], rays=len(rays),
                          first_ray_start=s0, local=(lx, lz), result=res))
cases += cases_box
nx.save('check_respawn_area', cases, image)
print(json.dumps(cases_box, indent=0)[:1500])
