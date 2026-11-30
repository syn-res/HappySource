"""Bounded original-x86 check of B9AA70, the target-cursor step used by enchant / heal / reincarnation / run-through /
armor-plate / wind-warp targeting (mode global 0x1168FF34 = 1 selects it in the shipped image).

Runs the original B9AA70 bytes, including the original CRT acos (1094638) and sin (10944E9) (executed, see
check_crt_math.py). Stubs (world access only; all named):
  1000E700  handle -> object: returns the dword at ECX (fixture handles are object pointers; 0 / 0xFFFFFE00 -> 0)
  5F9FB0    player -> slot index: returns 0          B9CF40 / 2D99B0: return fixture objects
  B97F00    mouse-targeting active?: returns 0 (stick path)
  E7EDC0    camera view object: returns 0             687F90: returns its argument
  B9A7C0    world -> screen projection (cdecl; out, worldPos, view): screen = (x, z) of the world point; returns
            false when the point's x is >= 9000 (off-screen fixture)
  2B7600    selection-list write: recorded
Fixture: slot S (+0x108 count, +4*i candidate handles, +0xF8 current, +0xFC anchor), candidates at +0x54 position
and +0xAC their own handle. Stick input struct: +0x10 x, +0x14 y (the routine uses (x, -y)).
Expected rule (static reading, FINDINGS 4): among candidates other than the current one and on screen, keep those
whose screen direction from the anchor is within 60 degrees (strict) of the stick; pick the minimum of
len * (1 + sin(angle)); strict '<' keeps the earlier candidate on ties; none -> selection unchanged, returns 0."""
import json, math, struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'extract_20261110'))
import nx
from unicorn import x86_const as ux

HERE = Path(__file__).resolve().parent
m, image = nx.machine()
SLOT, INPUT, ANCHOR = m.record, m.record + 0x1000, m.record + 0x1100
CAND = m.record + 0x2000            # candidates every 0x400
OBJ = m.record + 0x8000
writes = []
# Every transfer out of B9AA70 must be a named stub, the executed CRT acos / sin, or the stack-cookie check 1092CA0;
# the CRT routines' own scattered code is allowed to run (whole image), nothing else may be entered from B9AA70.
from unicorn import UC_HOOK_CODE
KNOWN_ENTRIES = {0xE700, 0x5F9FB0, 0x2D99B0, 0xB9CF40, 0xB97F00, 0xE7EDC0, 0xB9A7C0, 0x687F90, 0x2B7600,
                 0x1094638, 0x10944E9, 0x1092CA0}
entries, _state = [], {'inside': True}


def _track(uc, address, size, user):
    rva = address - image.base
    inside = 0xB9AA70 <= rva < 0xB9B270
    if not inside and _state['inside']:
        entries.append(rva)
    _state['inside'] = inside


m.uc.hook_add(UC_HOOK_CODE, _track)


def u32(a): return m.u32(a)


def deref(x):
    v = x.u32(x.ecx())
    x.ret(0 if v in (0, 0xFFFFFE00) or (v & 0xFFFFFE00) == 0xFFFFFE00 else v)


def project(x):
    sp = x.uc.reg_read(ux.UC_X86_REG_ESP)
    out, pos = x.u32(sp + 4), x.u32(sp + 8)
    px, pz = x.f(pos), x.f(pos + 8)
    if px >= 9000:
        x.ret(0)
        return
    x.f32(out, px)
    x.f32(out + 4, pz)
    x.ret(1)


def record_write(x):
    writes.append(dict(list=x.ecx() - SLOT, handle=x.arg(0), flag=x.arg(1)))
    x.ret(0, 8)


def run(stick, anchor, cands, current=None):
    m.uc.mem_write(m.record, b'\0' * 0xA000)
    writes.clear()
    m.f32(INPUT + 0x10, stick[0])
    m.f32(INPUT + 0x14, stick[1])
    m.f32(ANCHOR, anchor[0]); m.f32(ANCHOR + 4, 0.0); m.f32(ANCHOR + 8, anchor[1])
    ptrs = []
    for i, (x, z) in enumerate(cands):
        c = CAND + 0x400 * i
        m.f32(c + 0x54, x); m.f32(c + 0x58, 0.0); m.f32(c + 0x5C, z)
        m.put(c + 0xAC, c)
        m.put(SLOT + 4 * i, c)
        ptrs.append(c)
    m.put(SLOT + 0x108, len(cands))
    m.put(SLOT + 0xF8, ptrs[current] if current is not None else 0xFFFFFE00)
    m.stubs = {0xE700: deref, 0x5F9FB0: lambda x: x.ret(0), 0x2D99B0: lambda x: x.ret(OBJ),
               0xB9CF40: lambda x: x.ret(OBJ + 0x100, 4), 0xB97F00: lambda x: x.ret(0),
               0xE7EDC0: lambda x: x.ret(0, 4), 0xB9A7C0: project, 0x687F90: lambda x: x.ret(x.arg(0)),
               0x2B7600: record_write}
    # B9AA70(slot, ?, anchorWorldPos, input, ?) cdecl, 5 args (caller pops 0x14)
    entries.clear()
    _state['inside'] = True
    result = m.run(0xB9AA70, args=(SLOT, 0, ANCHOR, INPUT, 0), allowed=[(0, 0x4000000)])
    unknown = sorted(set(entries) - KNOWN_ENTRIES)
    assert not unknown, ('unexpected transfers out of B9AA70', [hex(u) for u in unknown])
    sel = u32(SLOT + 0xF8)
    chosen = ptrs.index(sel) if sel in ptrs else None
    return result & 0xff, chosen


def expect(stick, anchor, cands, current=None):
    d = (stick[0], -stick[1])
    n = math.hypot(*d)
    d = (d[0] / n, d[1] / n)
    best, pick = 3.4028234663852886e38, None
    for i, (x, z) in enumerate(cands):
        if i == current or x >= 9000:
            continue
        v = (x - anchor[0], z - anchor[1])
        ln = math.hypot(*v)
        u = (v[0] / ln, v[1] / ln)
        ang = math.acos(max(-1.0, min(1.0, u[0] * d[0] + u[1] * d[1])))
        if not math.degrees(ang) < 60:
            continue
        score = ln * (1 + math.sin(ang))
        if best > score:
            best, pick = score, i
    return pick


cases = []
for name, stick, anchor, cands, current in [
    ('nearest straight ahead wins', (1, 0), (0, 0), [(200, 0), (100, 0)], None),
    ('off-axis nearer beats on-axis farther (score len*(1+sin))', (1, 0), (0, 0), [(300, 0), (100, 100)], None),
    ('on-axis farther beats off-axis when sin penalty dominates', (1, 0), (0, 0), [(150, 0), (60, 80)], None),
    ('59 degrees accepted', (1, 0), (0, 0), [(math.cos(math.radians(59)) * 100, math.sin(math.radians(59)) * 100)], None),
    ('61 degrees rejected -> no change', (1, 0), (0, 0), [(math.cos(math.radians(61)) * 100, math.sin(math.radians(61)) * 100)], None),
    ('behind the stick rejected', (1, 0), (0, 0), [(-100, 0)], None),
    ('stick y is inverted (screen up = -y)', (0, 1), (0, 0), [(0, -100), (0, 100)], None),
    ('tie keeps the earlier candidate', (1, 0), (0, 0), [(100, 30), (100, -30)], None),
    ('current selection is skipped', (1, 0), (0, 0), [(100, 0), (200, 0)], 0),
    ('off-screen candidate skipped', (1, 0), (0, 0), [(9500, 0), (300, 0)], None),
    ('anchor offset is respected', (1, 0), (500, 500), [(600, 500), (400, 500), (700, 650)], None),
]:
    got_result, got = run(stick, anchor, cands, current)
    want = expect(stick, anchor, cands, current)
    want_result = 1 if want is not None else 0
    if current is not None and want is None:
        want = current
    assert got == want and got_result == want_result, (name, got, want, got_result)
    cases.append(dict(name=name, stick=stick, anchor=anchor, candidates=cands, current=current, chosen=got,
                      returned=got_result, list_writes=len(writes)))
    print('PASS', name, '-> chosen', got)
out = HERE / 'output' / 'check_target_rank.json'
out.write_text(json.dumps({'image_sha256': image.sha256, 'function': '00B9AA70', 'cases': cases, 'passed': len(cases)}, indent=1) + '\n', 'utf-8')
print(len(cases), 'cases ->', out)
