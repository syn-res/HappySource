"""Bounded original gate speed conversion, phase update and team mapping."""
import json
import math
import struct

from native_checks import fixture, recover


def main():
    image = recover.resolver.Image()
    m = fixture.Machine(image)
    command, actor, context, vtable = m.record, m.owner, m.context, m.snapshot
    cases = []

    def check(name, actual, expected):
        assert math.isclose(actual, expected, rel_tol=1e-6, abs_tol=1e-5), (name, actual, expected)
        cases.append(dict(name=name, actual=actual, expected=expected))

    m.put(command, vtable)
    m.put(vtable + 8, image.base + 0x1092ca0)
    for speed in (4, -4, 0, 1.5):
        m.f32(command + 0x14, speed)
        m.stubs = {0x1092ca0: lambda machine: machine.ret(pop=4)}
        m.run(0x58ef10, [context], ecx=command, allowed=[(0x58ef10, 0x58ef44)])
        converted = m.f(command + 0x14)
        check(f'gate authored speed {speed} converted to per second', converted, speed * 60)
        m.stubs = {0x413e50: lambda machine: machine.ret(actor)}
        m.put(context + 4, actor)
        m.run(0x58ef90, [context], ecx=command, allowed=[(0x58ef90, 0x58efd0)])
        check(f'gate setter forwards converted speed {speed}', m.f(actor + 0x110), converted)
        m.stubs = {0x1092ca0: lambda machine: machine.ret(pop=4)}
        m.run(0x58ef50, [context], ecx=command, allowed=[(0x58ef50, 0x58ef84)])
        check(f'gate speed {speed} inverse conversion', m.f(command + 0x14), speed)

    m.stubs = {}
    m.put(m.frame - 0x338, actor)
    m.put(m.frame + 0x10, context)
    for phase, velocity, dt, expected in (
        (0, 240, 1 / 60, 4), (396, 240, 1 / 60, 400), (399, 240, 1, 400),
        (400, -240, 1 / 60, 396), (4, -240, 1 / 60, 0), (1, -240, 1, 0),
        (123, 0, 1, 123),
    ):
        m.f32(actor + 0x50, phase)
        m.f32(actor + 0x110, velocity)
        m.f32(context + 8, dt)
        m.run(0x582efe, allowed=[(0x582efe, 0x582ff2)], stops=[0x582ff2], fragment=True)
        check(f'gate phase {phase} with velocity {velocity} and dt {dt}', m.f(actor + 0x50), expected)

    for initial, velocity, expected in ((0, 240, 400), (400, -240, 0)):
        m.f32(actor + 0x50, initial)
        m.f32(actor + 0x110, velocity)
        m.f32(context + 8, 1 / 60)
        for _ in range(100):
            m.run(0x582efe, allowed=[(0x582efe, 0x582ff2)], stops=[0x582ff2], fragment=True)
        check('gate completes 100 fixed 60 Hz ticks', m.f(actor + 0x50), expected)

    for owner_team in (0, 1, 2):
        m.put(actor + 0x1c, owner_team)
        m.stubs = {0x4081d0: lambda machine: machine.ret(actor)}
        for mode in (1, 2, 3):
            expected = 2 if mode == 1 or owner_team == 2 else 1 - owner_team if mode == 2 else owner_team
            result = m.run(0x58af90, [mode, context], allowed=[(0x58af90, 0x58b003)])
            check(f'trap team mode {mode} with owner team {owner_team}', result, expected)
    m.stubs = {0x4081d0: lambda machine: machine.ret(0)}
    for mode in (2, 3):
        result = m.run(0x58af90, [mode, context], allowed=[(0x58af90, 0x58b003)])
        check(f'trap team mode {mode} with absent owner', result, 2)

    (recover.HERE / 'output/gate_checks.json').write_text(json.dumps(
        dict(image_sha256=image.sha256, cases=cases), indent=2) + '\n', 'utf-8')
    print(f'{len(cases)} bounded original gate checks passed')


if __name__ == '__main__':
    main()
