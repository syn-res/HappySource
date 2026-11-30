"""Bot route search pieces, original x86 (Unicorn, no stubs): blocking rule 437AA0(tag, team) and edge cost
43ABA0(&posA, &posB) (through 454A00)."""
import math, struct
import nx
from unicorn import x86_const as ux
m, image = nx.machine()
cases = []
def st0():
    top = (m.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11) & 7
    mant, ex = m.uc.reg_read(getattr(ux, f'UC_X86_REG_FP{top}'))
    if mant == 0: return 0.0
    v = mant * 2.0 ** ((ex & 0x7FFF) - 16383 - 63)
    return -v if ex & 0x8000 else v
for tag in (0, 5, -1, -2, -3):
    for team in (0, 1, 2):
        m.stubs = {}
        r = m.run(0x437aa0, args=[tag & 0xffffffff, team], allowed=nx.WHOLE) & 0xff
        want = 1 if tag == -1 else (team == 0 if team in (0, 1) else 1) if tag == -2 else \
            (team == 1 if team in (0, 1) else 1) if tag == -3 else 0
        assert r == int(want), (tag, team, r)
        cases.append(dict(name='437AA0 blocked', tag=tag, team=team, blocked=bool(r)))
A, B = m.record, m.record + 0x40
for a, b in (((0, 0, 0), (300, 0, 400)), ((10, 50, -20), (10, 350, -20)), ((-5129.9, 151.1, -3769.4), (-4885.2, 100, -5144.8))):
    for i, v in enumerate(a): m.f32(A + 4 * i, v)
    for i, v in enumerate(b): m.f32(B + 4 * i, v)
    m.stubs = {}
    m.run(0x43aba0, args=[A, B], ecx=m.owner, allowed=nx.WHOLE)
    got = st0(); want = math.hypot(a[0] - b[0], a[2] - b[2])  # horizontal (XZ) distance
    assert abs(got - want) < 1e-2 * max(1, want), (a, b, got, want)
    cases.append(dict(name='43ABA0 edge cost = XZ distance', a=a, b=b, cost=got))
nx.save('check_route', cases, image)
