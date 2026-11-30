"""Execute bounded PC 1.70 gameplay decisions with synthetic records, offline."""
from pathlib import Path
import json
import math
import struct
import sys

HERE = Path(__file__).resolve().parent
OUT = HERE / "output"
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parents[2] / "work/codex/hud_recovery"))
import recover
from native_checks import Machine, ux

image = recover.resolver.Image()
assert image.sha256 == "67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa"
m = Machine(image)
m.uc.reg_write(ux.UC_X86_REG_FPCW, 0x27f)
m.uc.reg_write(ux.UC_X86_REG_MXCSR, 0x1f80)
results = []


def record(group, **values):
    results.append({"group": group, **values})


def bits(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


def vector(addr, xyz):
    m.uc.mem_write(addr, struct.pack("<3f", *xyz))


def x87_value():
    top = (m.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11) & 7
    mantissa, exponent = m.uc.reg_read(ux.UC_X86_REG_FP0 + top)
    magnitude = math.ldexp(mantissa, (exponent & 0x7fff) - 16383 - 63)
    return -magnitude if exponent & 0x8000 else magnitude


def sqrt_service(machine):
    # Stand in for the standard library square root. The game passes and returns ST(0).
    value = math.sqrt(x87_value())
    mantissa, exponent = math.frexp(value)
    top = (machine.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11) & 7
    machine.uc.reg_write(ux.UC_X86_REG_FP0 + top,
                         (int(mantissa * 2**64), 16382 + exponent if value else 0))
    machine.ret()


cookie = {0x1092ca0: lambda x: x.ret(x.uc.reg_read(ux.UC_X86_REG_EAX))}
state = m.record
motion = m.context
cmd = m.output
m.put(m.snapshot + 8, m.owner)
m.put(m.owner + 0x38, motion)
m.put(m.snapshot + 12, state)
m.f32(cmd + 0x14, 38)

# Run the MSVC rounding routine in isolation on finite animation frames. The game
# calls it as a double-taking function returning ST(0).
math_sections = [(s.VirtualAddress, s.VirtualAddress + s.SizeOfRawData) for s in image.code]
for sample in (37.01, 37.99, 38., 38.25, 78.5, 78.99, 79.):
    m.stubs = {}
    m.run(0x1097790, struct.unpack("<II", struct.pack("<d", sample)), allowed=math_sections)
    assert x87_value() == math.ceil(sample), (sample, x87_value())
    record("motion predicate rounding", frame=sample, rounded=x87_value())

# The polymorphic type query is a fixture. The command, motion-end branch, frame
# comparison, state bit and buffered selector all execute natively.
for fps_frame, end, latch, buffered in (
        (37.99, 80, 1, 1), (38, 80, 1, 1), (38.25, 80, 1, 1),
        (38, 80, 1, 0), (30, 80, 0, 1), (78, 80, 1, 1), (78.25, 80, 1, 1), (79, 80, 1, 1)):
    m.byte(m.snapshot, 0x55)
    m.put(state + 0x20, 0)
    m.byte(state + 0x24, 0xa0 | latch)
    m.f32(motion + 0xbc, fps_frame)
    m.f32(motion + 0x9c, end)
    m.stubs = {0x3bc160: lambda x: x.ret(x.arg(0))}
    m.run(0x608500, [m.snapshot], ecx=cmd,
          allowed=math_sections)
    flag = m.uc.mem_read(state + 0x24, 1)[0]
    complete = m.uc.mem_read(m.snapshot, 1)[0]
    at_end = math.ceil(fps_frame) >= end - 1
    crossed = bool(latch and fps_frame >= 38 and not at_end)
    assert flag == (0xa0 | (0 if crossed else latch)), (fps_frame, flag)
    assert complete == int(crossed or at_end), (fps_frame, complete)
    m.put(state + 0x20, 0)
    m.put(m.owner + 0x3c, 1)
    m.put(m.owner + 0x3f0, buffered)
    m.put(image.base + 0x1cbf1e8, 1)
    selected = []
    m.stubs = {0x6a0a80: lambda x: x.ret(0, 8),
               0x694d00: lambda x: (selected.append(x.arg(0)), x.ret(0, 8))[-1]}
    m.run(0x6a86e0, [state, 0, motion], ecx=m.owner, allowed=[(0x6a86e0, 0x6a8915)])
    assert len(selected) == int(buffered and not flag & 1)
    record("AttackWait to buffered selector", frame=fps_frame, clip_frames=end, initial_bit=latch,
           pending=buffered, command_complete=complete, byte_after_wait=flag, swing_started=bool(selected))

for count, life, press, dt, want_n, want_t in (
        (0, 0, 1, .125, 1, .375), (3, .125, 1, .125, 4, .375),
        (4, .25, 1, .125, 4, .125), (4, .125, 1, .125, 0, .5),
        (1, .125, 0, .25, 0, .5), (0, .125, 0, .25, 0, 0)):
    m.put(m.owner + 0x3e4, 2 if press else 0)
    m.put(m.owner + 0x3ec, 0)
    m.put(m.owner + 0x3f0, count)
    m.f32(m.owner + 0x3f4, life)
    m.stubs = {}
    m.run(0x6a4b80, [bits(dt)], ecx=m.owner, allowed=[(0x6a4b80, 0x6a4cc0)])
    assert (m.u32(m.owner + 0x3f0), m.f(m.owner + 0x3f4)) == (want_n, want_t)
    record("attack input lifetime", count=count, life=life, press=press, dt=dt, pending=want_n, seconds=want_t)

# Feed one edge into the two real caller fragments. Grouped scans pass 0 to the projection
# for the height term. Global scans pass 1, which flattens all three positions.
a, b, q = m.record + 0x800, m.record + 0x900, m.record + 0xa00
geometry = [(0x437dd0, 0x437e6c), (0x437ed0, 0x437fef), (0x438260, 0x4384d9),
            (0x454a00, 0x454b3b), (0x457140, 0x45746d), (0x45d720, 0x45d7ac),
            (0x33c2e0, 0x33c316)]
for y in (0, 90, -90):
    vector(a, (0, 30, 0))
    vector(b, (100, 130, 0))
    vector(q, (40, y, 6))
    for grouped, entry, stop, pair, distance, height in (
            (False, 0x43a0ea, 0x43a133, 0x160, 0x14c, 0x13c),
            (True, 0x43a4eb, 0x43a534, 0xe4, 0xd0, 0xc0)):
        m.put(m.stack + pair, a)
        m.put(m.stack + pair + 4, b)
        m.put(m.frame + 12, q)
        m.stubs = {**cookie, 0x1094f10: sqrt_service}
        m.run(entry, allowed=[(entry, stop), *geometry], stops=[stop], fragment=True)
        d, h = m.f(m.stack + distance), m.f(m.stack + height)
        t = min(1, max(0, (40 + y - 30) / 200))
        expected_h = abs((30 + 100*t if grouped else 0) - y)
        assert abs(d - 6) < .001 and abs(h - expected_h) < .001, (grouped, d, h, expected_h)
        m.f32(m.misc + 8, d)
        m.f32(m.misc + 12, h)
        m.run(0x43aa00, ecx=m.misc, allowed=[(0x43aa00, 0x43aa3e)])
        score = x87_value()
        assert abs(score - (d + 3 * h)) < .001
        record("route edge score", grouped=grouped, query_y=y, horizontal=d, height_term=h, score=score)

for blocked_a, blocked_b, position, expected in (
        (0, 1, (99, 130, 0), a), (1, 0, (0, 30, 0), b),
        (0, 0, (50, 80, 0), a), (1, 1, (90, 120, 0), b)):
    vector(q, position)
    m.put(m.misc, a)
    m.put(m.misc + 4, b)
    answers = iter([blocked_a, blocked_b])
    m.stubs = {**cookie, 0x403e90: lambda x: x.ret(next(answers)), 0x1094f10: sqrt_service}
    node = m.run(0x43aa40, [m.misc, q], allowed=[(0x43aa40, 0x43ab51),
                 (0x4386b0, 0x4386d1), *geometry])
    assert node == expected
    record("route endpoint", probe=[blocked_a, blocked_b], point=position, selected="A" if node == a else "B")

# Script setter -> same 3x4 table -> respawn clock. Exercise rows, fallback and the real tick.
base = image.base + 0x1cd30a8
for target in range(3):
    for kind in range(4):
        m.run(0x4edfd0, [target, kind, target * 10 + kind + 5], allowed=[(0x4edfd0, 0x4ee007)])
        assert m.u32(base + 0x4c + 16 * target + 4 * kind) == target * 10 + kind + 5
m.put(base + 0x1c, 7)
m.put(base + 0x20, 12)
m.put(base + 0x24, 15)
m.put(m.owner + 0xc, 2)
for player, color, mode, penalty, override, cap, rate, expected in (
        (1, 0, 2, 0, 7, False, 1, 7), (0, 1, 2, 1, 17, False, 1, 17),
        (0, 0, 2, 0, 27, False, .5, 13), (0, 0, 2, 1, 27, True, 1, 4),
        (0, 0, 2, 0, -1, False, 1, 25), (0, 0, 2, 1, -1, False, 1, 26),
        (0, 0, 3, 1, -1, False, 1, 15), (0, 0, 1, 1, -1, False, 1, 12),
        (0, 0, 0, 0, -1, False, 1, 7), (1, 1, 2, 0, 0, True, 1, 0)):
    row = 0 if player else 1 if color == 1 else 2
    m.run(0x4edfd0, [row, mode, override], allowed=[(0x4edfd0, 0x4ee007)])
    m.byte(state + 4, player)
    m.put(state + 0x1c, color)
    m.put(m.owner + 0x1c, mode)
    m.byte(m.owner + 0x18, penalty)
    m.stubs = {**cookie, 0xa64260: lambda x: x.ret(cap)}
    m.run(0x6f08b0, [state, bits(rate)], ecx=m.owner,
          allowed=[(0x6f08b0, 0x6f093e), (0x6f02a0, 0x6f040e)])
    assert m.u32(m.owner + 0x24) == expected
    assert math.isclose(m.f(m.owner + 0x20), expected + .9999, abs_tol=.00001)
    record("respawn duration", row=row, kind=mode, penalty=penalty, override=override, cap=cap,
           multiplier=rate, seconds=expected)
for hz in (30, 60):
    m.run(0x6f0910, [7], ecx=m.owner, allowed=[(0x6f0910, 0x6f093e)])
    ticks = 0
    while not m.run(0x6f0940, ecx=m.owner, allowed=[(0x6f0940, 0x6f0959)]) & 0xff:
        m.run(0x6f0850, [bits(1/hz)], ecx=m.owner, allowed=[(0x6f0850, 0x6f08a1)])
        ticks += 1
        assert ticks <= 7*hz + 1
    assert ticks == 7 * hz
    record("respawn countdown", hz=hz, ticks=ticks)

# 6F19B0 records an integer clock difference, then classifies the death packet.
# A separate profile (packet +0C, or a recent credited profile) controls SPECIAL.
for start_time, end_time, elapsed in ((8, 28, 20), (8, 29, 21), (0, 30, 0), (30, 0, 0)):
    m.put(m.owner + 0x10, start_time)
    m.put(m.owner + 0x14, end_time)
    m.stubs = {}
    value = m.run(0x6f07d0, ecx=m.owner, allowed=[(0x6f07d0, 0x6f0817)])
    assert value == elapsed
    record("life stamp difference", start=start_time, end=end_time, elapsed=value)

for reason, profile, flagged, elapsed, kind, penalty in (
        (0x3a, True, 1, 20, 3, 0), (0x3a, False, 0, 21, 3, 0),
        (1, True, 1, 20, 2, 1), (1, True, 1, 21, 2, 0),
        (1, True, 0, 20, 1, 1), (1, True, 0, 21, 0, 0),
        (1, False, 0, 0, 1, 1), (1, False, 0, 21, 0, 0)):
    m.put(m.frame - 0x700, m.owner)
    m.put(m.frame + 8, m.snapshot)
    m.put(m.frame - 0x34, elapsed)
    m.put(m.frame - 0x2c, state if profile else 0)
    m.byte(state + 4, flagged)
    m.put(m.snapshot, 7)
    m.put(m.snapshot + 4, reason)
    m.run(0x6f2750, allowed=[(0x6f2750, 0x6f2805)], stops=[0x6f2804], fragment=True)
    assert m.u32(m.owner + 0x7c) == 7
    assert m.u32(m.owner + 0x8c) == kind and m.uc.mem_read(m.owner + 0x88, 1)[0] == penalty
    record("death timer dispatch", reason=reason, profile=profile, flagged=flagged,
           elapsed=elapsed, kind=kind, penalty=penalty)

(OUT / "native-checks.json").write_text(json.dumps({"image_sha256":image.sha256, "cases":results}, indent=2) + "\n")
print(f"PASS {len(results)} bounded native cases")
