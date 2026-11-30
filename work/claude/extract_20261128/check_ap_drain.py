"""Bounded original-x86 check of 6AF880, the AP debit at the start of the mage shot selector 6AF990 (and 6AFF70).

Runs the original bytes of 6AF880 only. Stubs (the only non-original code):
  7147B0(team)          per-team AP factor (cdecl, returns float in ST0)      -> stub page `fld [v]; ret`
  693950(this, skill)   effective skill cost (thiscall ret 4, float in ST0)    -> stub page `fld [v]; ret 4`
Fixture: actor record with +0x38 team, +0x4C AP, +0x5B8 -> status object; status slot 2 fields +0x194 / +0x18C
(slot stride 0x10 from +0x174 / +0x16C, the layout Codex recovered for slot 1 in 3FBB10).

Asserts, for each case: whether AP changed, the exact new AP (cost * factor * scale subtracted, clamped at 0.0),
and that the skill id passed to the cost function is 13 (Lightning Bolt)."""
import struct
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'extract_20261110'))
import nx
from unicorn import x86_const as ux

m, image = nx.machine()
STUB = 0x50000200            # inside the fixture's mapped 0x50000000 page block
VALS = 0x50000300
F_TEAM, F_COST = VALS, VALS + 4
# fld dword [F_TEAM]; ret            fld dword [F_COST]; ret 4
m.uc.mem_write(STUB, b'\xd9\x05' + struct.pack('<I', F_TEAM) + b'\xc3')
m.uc.mem_write(STUB + 0x10, b'\xd9\x05' + struct.pack('<I', F_COST) + b'\xc2\x04\x00')
STUB_RVA = STUB - image.base
seen = {}


def to_stub(offset, record=None):
    def f(x):
        if record:
            seen[record] = x.arg(0)
        x.uc.reg_write(ux.UC_X86_REG_EIP, STUB + offset)
    return f


neg_one = struct.unpack('<f', image.read(0x13B04BC, 4))[0]
zero = struct.unpack('<f', image.read(0x139BDC4, 4))[0]
assert neg_one == -1.0 and zero == 0.0, (neg_one, zero)

actor, status = m.record, m.record + 0x4000
cases = []


def run(a194, b18c, ap, team_factor, cost, scale, team=1):
    m.uc.mem_write(actor, b'\0' * 0x8000)
    m.put(actor + 0x5B8, status)
    m.put(actor + 0x38, team)
    m.f32(actor + 0x4C, ap)
    m.f32(status + 0x194, a194)
    m.f32(status + 0x18C, b18c)
    m.f32(F_TEAM, team_factor)
    m.f32(F_COST, cost)
    seen.clear()
    m.stubs = {0x7147B0: to_stub(0, 'team_arg'), 0x693950: to_stub(0x10, 'skill_arg')}
    m.run(0x6AF880, args=(0x1234, struct.unpack('<I', struct.pack('<f', scale))[0]), ecx=actor,
          allowed=[(0x6AF880, 0x6AF990), (STUB_RVA, STUB_RVA + 0x20)])
    return m.f(actor + 0x4C), dict(seen)


def f32(v):
    return struct.unpack('<f', struct.pack('<f', v))[0]


for name, a, b, ap, tf, cost, scale, debit in [
    ('slot2 inactive: suppressing value positive', 1.0, 5.0, 100.0, 1.0, 15.0, 1.0, False),
    ('slot2 active: remaining time positive', 0.0, 5.0, 100.0, 1.0, 15.0, 1.0, True),
    ('slot2 active: -1.0 sentinel (no time limit)', 0.0, -1.0, 100.0, 1.0, 15.0, 1.0, True),
    ('slot2 inactive: remaining time 0', 0.0, 0.0, 100.0, 1.0, 15.0, 1.0, False),
    ('slot2 inactive: other negative value', -3.0, -2.0, 100.0, 1.0, 15.0, 1.0, False),
    ('scaled debit (scale 1/30)', 0.0, 5.0, 100.0, 1.0, 15.0, 1 / 30, True),
    ('scaled debit (scale 1/60)', 0.0, 5.0, 100.0, 1.0, 15.0, 1 / 60, True),
    ('team factor multiplies the cost', 0.0, 5.0, 100.0, 1.5, 15.0, 1.0, True),
    ('clamp at 0 when AP is short', 0.0, 5.0, 10.0, 1.0, 15.0, 1.0, True),
    ('exactly zero stays zero', 0.0, 5.0, 15.0, 1.0, 15.0, 1.0, True),
]:
    got, args = run(a, b, ap, tf, cost, scale)
    if debit:
        # 6AF936: fmul -> cost_factor(ST0) * team_factor stored as float, then * scale (mulss), AP - that, clamp 0 if AP <= 0
        product = f32(f32(cost * tf) * f32(scale))
        want = f32(ap - product)
        if not zero < want:
            want = 0.0
        assert abs(got - want) < 1e-6, (name, got, want)
        assert args.get('skill_arg') == 13, args
    else:
        assert got == ap and not args, (name, got, args)
    cases.append(dict(name=name, status_194=a, status_18c=b, ap_before=ap, team_factor=tf, cost=cost, scale=scale,
                      debited=debit, ap_after=got, cost_skill_id=args.get('skill_arg'), team_arg=args.get('team_arg')))
nx.save('check_ap_drain', cases, image)
import shutil
shutil.move(str(Path(nx.__file__).parent / 'output' / 'check_ap_drain.json'), str(Path(__file__).parent / 'output' / 'check_ap_drain.json'))
print('moved to', Path(__file__).parent / 'output' / 'check_ap_drain.json')
