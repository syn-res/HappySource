"""Exercise bounded original x86 movement and path-reader routines."""
import importlib.util
import json
from math import isclose
import struct

import recover

fixture_path = recover.ROOT / 'work/codex/hud_recovery/native_checks.py'
spec = importlib.util.spec_from_file_location('path_mover_fixture', fixture_path)
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)


def main():
    image = recover.resolver.Image()
    m = fixture.Machine(image)
    owner = m.record
    record = m.owner
    cases = []

    def run(entry, end, args=(), context=owner, also=()):
        return m.run(entry, args=args, ecx=context, allowed=[(entry, end), *also])

    def check(name, got, expected):
        assert isclose(got, expected, rel_tol=1e-6, abs_tol=1e-6), (name, got, expected)
        cases.append(dict(name=name, actual=got, expected=expected))

    for leg, points, spacing, last, travel_time in (
        (0, 155, 100, 40.59067154, 30), (1, 119, 100, 6.53032875, 20), (0, 17, 200, 19, 12),
    ):
        m.put(owner + 0x108, leg)
        m.put(owner + 0xa8, record)
        m.put(record + 0x20, points)
        m.f32(record + 0x2c, spacing)
        m.f32(record + 0x30, last)
        m.f32(owner + 0xec + leg * 4, travel_time)
        run(0x5d4750, 0x5d47d9)
        rate = ((points - 2) * spacing + last) / (travel_time - 2)
        check(f'raft cruise speed for leg {leg} with {points} points', m.f(owner + 0x118), rate)
        for t, fraction in ((0, 0), (1, .5), (2, 1), (travel_time - 2, 1), (travel_time - 1, .5), (travel_time, 0)):
            m.f32(owner + 0x114, t)
            run(0x5d47e0, 0x5d48ed, also=[(0xe5d0b0, 0xe5d0c8)])
            check(f'raft sampled speed at t={t} for {points} points', m.f(owner + 0xb8), rate * fraction)

    for route, legs, points, seconds in ((1, 6, 85, 4), (4, 6, 68, 4), (2, 4, 193, 8)):
        m.put(owner + 0x1e4, route)
        m.put(owner + 0x1ac, legs)
        m.put(owner + 0x168, record)
        m.put(record + 0x20, points)
        m.f32(record + 0x2c, 100)
        m.f32(record + 0x30, 12.5)
        m.f32(owner + 0x1b0 + ((route - 1) % legs) * 4, seconds)
        run(0x589cd0, 0x589d65, also=[(0xe5d0b0, 0xe5d0c8)])
        check(f'CircuitDamage rate with route {route}, {legs} legs and {points} points',
              m.f(owner + 0x178), ((points - 1) * 100 + 12.5) / seconds)

    m.stubs = {0x5f50: lambda machine: machine.ret(machine.ecx())}
    for family in (0, 1):
        m.uc.mem_write(owner, b'\0' * 0x300)
        m.uc.mem_write(record, b'\0' * 0x80)
        for i in range(8):
            m.f32(record + 0x24 + 4 * i, 11 + 2 * i)
        m.put(record + 0x44, 4)
        m.put(record + 0x48, family)
        run(0x584ee0, 0x585095, args=[0, 0, record])
        check(f'CircuitDamage family {family}', m.u32(owner + 0x148), family)
        check(f'CircuitDamage starting path family {family}', m.u32(owner + 0x1a8), 4)
        check(f'CircuitDamage current path family {family}', m.u32(owner + 0x1e4), 4)
        check(f'CircuitDamage leg count family {family}', m.u32(owner + 0x1ac), 6 if family == 0 else 4)
        for i in range(6):
            check(f'CircuitDamage duration {i} family {family}', m.f(owner + 0x1b0 + i * 4),
                  11 + 2 * i if family == 0 or i < 4 else 0)
        check(f'CircuitDamage first-path wait family {family}', m.f(owner + 0x1c8), 23 if family == 0 else 0)
        check(f'CircuitDamage other-path wait family {family}', m.f(owner + 0x1cc), 25)

    m.f32(record + 0x24, 500)
    m.put(record + 0x28, 3)
    m.put(record + 0x2c, 1)
    run(0x5add20, 0x5adda2, args=[0x1234, 0, record])
    check('Fish configured speed', m.f(owner + 0x12c), 500)
    check('Fish configured model', m.u32(owner + 0x130), 3)
    check('Fish configured file family', m.u32(owner + 0x134), 1)
    check('Fish path name pointer', m.u32(owner + 0x138), 0x1234)

    bound_paths = []

    def bind_raft(machine):
        bound_paths.append(machine.u32(owner + 0x104))
        machine.ret()

    m.stubs = {0x5d4ae0: bind_raft}
    for family, initial_facing in ((0, 0), (0, 1), (1, 0), (1, 1)):
        m.put(owner + 0xf8, family)
        m.put(owner + 0x104, 1)
        m.put(owner + 0x100, initial_facing)
        for expected_leg in (2, 1, 2, 1):
            run(0x5d49d0, 0x5d4ad4)
            check(f'Raft family {family} next numbered leg', m.u32(owner + 0x104), expected_leg)
            check(f'Raft family {family} duration slot', m.u32(owner + 0x108), expected_leg - 1)
        check(f'Raft family {family} facing after complete cycles', m.u32(owner + 0x100), initial_facing)
    assert bound_paths == [2, 1, 2, 1] * 4

    payload = m.context
    name = m.snapshot
    path_entries = (
        (b'first', 108), (b'1234567890123456789', 132),
    )
    m.put(owner + 4, payload)
    m.put(payload, len(path_entries))
    for padding in (b'\0' * 12, bytes(range(1, 13))):
        for index, (label, offset) in enumerate(path_entries):
            data = struct.pack('<20s12sIIIff', label, padding, 2, 0, offset, 100, 73)
            m.uc.mem_write(payload + 4 + index * 52, data)
            m.uc.mem_write(payload + offset, struct.pack('<6f', 5, 2, 7, 5, 2, 80))
        m.uc.mem_write(name, path_entries[-1][0] + b'\0')
        m.stubs = {0xe5c310: lambda machine: machine.ret()}
        check('GPT bind return', run(0xe5c630, 0xe5c723, args=[name]) & 255, 1)
        check('GPT selected record', m.u32(owner + 8) - payload, 56)
        check('GPT selected point offset', m.u32(owner + 0xc) - payload, 132)

    out = recover.HERE / 'output/native_checks.json'
    out.write_text(json.dumps(dict(image_sha256=image.sha256, cases=cases), indent=2) + '\n', 'utf-8')
    print(f'{len(cases)} original x86 checks passed')


if __name__ == '__main__':
    main()
