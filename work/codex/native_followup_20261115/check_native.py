"""Bounded native checks. External calls are explicit recording stubs."""
from pathlib import Path
import json
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "work/codex/hud_recovery"))
import recover
from native_checks import Machine

image = recover.resolver.Image()
m = Machine(image)
cases = []

# Actual combo action selection, with the common update and action-start services stubbed.
for index in range(6):
    for blocked in (False, True):
        for buffered in (0, 1):
            m.clear()
            m.uc.mem_write(m.owner, b"\0" * 0x1000)
            m.put(image.base + 0x1cbf1e8, 1)  # the table's lazy initialization has already run
            m.put(m.owner + 0x3c, 1)  # bypass the class-0 enchant-special branch
            m.put(m.owner + 0x3f0, buffered)
            m.put(m.record + 0x20, index)
            m.byte(m.record + 0x24, int(blocked))
            seen = []
            m.stubs = {
                0x6a0a80: lambda x: x.ret(0, 8),
                0x694d00: lambda x: (seen.append(x.arg(0)), x.ret(0, 8))[1],
            }
            m.run(0x6a86e0, args=[m.record, m.context, m.context], ecx=m.owner,
                  allowed=[(0x6a86e0, 0x6a8915)])
            active = buffered > 0 and not blocked
            assert seen == ([image.base + 0x1cbf1b8 + index * 8] if active else []), (index, blocked, buffered, seen)
            assert m.u32(m.record + 0x20) == ((index + 1) % 6 if active else index)
            assert m.u32(m.owner + 0x3f0) == (buffered - 1 if active else buffered)
            cases.append(dict(name="six-action native table and wrap", index=index, blocked=blocked,
                              buffered=buffered, selected_index=index if active else None,
                              next_index=m.u32(m.record + 0x20)))

# Gate command consumption from the inspected branch. The input-to-command producer is outside this fragment.
for pending in (0, 1):
    m.clear()
    m.put(m.stack + 0x174, m.record)
    m.put(m.stack + 0x7e8, m.owner)
    m.byte(m.record + 0xd, pending)
    seen = []
    m.stubs = {0x413e50: lambda x: x.ret(m.context),
               0x583d90: lambda x: (seen.append(x.ecx()), x.ret())[1]}
    m.run(0x67b04b, allowed=[(0x67b04b, 0x67b08e)], stops=[0x67b08e], fragment=True)
    assert seen == ([m.context] if pending else [])
    assert bytes(m.uc.mem_read(m.record + 0xd, 1)) == b"\0"
    cases.append(dict(name="pending gate request consumed", pending=pending, requests=len(seen)))

# The configured gimmick key contributes bit 8 to separate pressed and held masks.
for key in (69, 71):  # E and an edited G binding
    for pressed, held in ((0, 0), (1, 0), (0, 1), (1, 1)):
        m.clear()
        m.uc.mem_write(m.keys, b"\0" * 0x1000)
        m.byte(m.keys + key * 8 + 8, pressed)
        m.byte(m.keys + key * 8 + 9, held)
        m.stubs = {0x311130: lambda x: x.ret(m.keys)}
        m.run(0x814a50, args=[m.record, key, 8, m.context], allowed=[(0x814a50, 0x814c0f)])
        assert m.u32(m.record + 8) == held * 8
        assert m.u32(m.record + 12) == pressed * 8
        cases.append(dict(name="configured gimmick key mask", key=key, pressed=pressed, held=held))

# Build-action elapsed time uses dt, including with 60 action frames per second.
for rate in (30, 60):
    m.clear()
    m.f32(m.context + 8, 1 / rate)
    m.stubs = {0x6a0a80: lambda x: x.ret(0, 8)}
    for _ in range(rate):
        m.run(0x6a9020, args=[m.record, 0, m.context], ecx=m.owner, allowed=[(0x6a9020, 0x6a9053)])
    assert abs(m.f(m.record + 0x20) - 1) < 1e-5
    cases.append(dict(name="construction action elapsed seconds", rate=rate, elapsed=m.f(m.record + 0x20)))
    m.f32(m.record + 0x30, 0.75)
    for _ in range(rate):
        m.run(0x6b4d20, args=[m.record, 0, m.context], ecx=m.owner, allowed=[(0x6b4d20, 0x6b4d74)])
    assert m.f(m.record + 0x30) == 0
    cases.append(dict(name="native reel timer subtracts seconds and clamps", rate=rate, after_one_second=0))

# The attack-SE command has native overrides before the cue is dispatched.
for kind in range(6):
    m.clear()
    m.uc.mem_write(m.owner, b"\0" * 0x1000)
    m.put(m.context + 4, m.owner)
    m.put(m.owner + 0x460, kind)
    m.put(m.record + 0x14, 40150)
    seen = []
    m.stubs = {0x2b7a10: lambda x: x.ret(m.owner),
               0x6c9690: lambda x: (seen.append(x.arg(1)), x.ret())[1],
               0x1092ca0: lambda x: x.ret()}
    m.run(0x60dd60, args=[m.context], ecx=m.record, allowed=[(0x60dd60, 0x60de38)])
    want = 140500 if kind == 1 else 40050 if kind == 4 else 40150
    assert seen == [want], (kind, seen)
    cases.append(dict(name="native attack sound override", actor_field_460=kind, input_id=40150, output_id=want))

# At initialization the two coloured EXP flash roots are hidden, their inner art is visible.
m.clear()
m.put(m.frame - 0x18, m.record)
m.stubs = {0xc0ae70: lambda x: x.ret(0, 12)}
bridges = [(0x2469f04, 0x2469f10), (0x246e117, 0x246e11f), (0x15ea82b, 0x15ea837)]
m.run(0xbd08d3, allowed=[(0x1000, 0x1400000), (0x2496000, 0x4000000), *bridges],
      stops=[0xbd099a], fragment=True)
states = {hex(offset): bool(bytes(m.uc.mem_read(m.record + offset + 0x30, 1))[0])
          for offset in (0xa30, 0xf38, 0x1440, 0x1948)}
assert states == {"0xa30": False, "0xf38": True, "0x1440": False, "0x1948": True}, states
cases.append(dict(name="EXP flash initialization visibility", displays=states,
                  limitation="entry is a known continuation, descriptor and movie binding are fixtures"))

report = dict(image_sha256=image.sha256, passed=len(cases), cases=cases,
              limitation="External services are explicit stubs. Combo cases check cycling, not AttackWait delivery.")
(HERE / "output/check_native.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
print(len(cases), "bounded native cases passed")
