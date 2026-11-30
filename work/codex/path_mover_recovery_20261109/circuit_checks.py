"""Check the original CircuitDamage request, HP subtraction and effect-9 gate."""
import json
import math
import struct

from native_checks import fixture, recover


def main():
    image = recover.resolver.Image()
    m = fixture.Machine(image)
    damage_owner, victim, body, effects = m.record, m.owner, m.context, m.snapshot
    hit = effects + 0x1000
    state = effects + 0x2000
    cases = []

    def check(name, actual, expected):
        assert math.isclose(actual, expected, rel_tol=1e-6, abs_tol=1e-6), (name, actual, expected)
        cases.append(dict(name=name, actual=actual, expected=expected))

    requests = []

    def record_request(machine):
        sp = machine.uc.reg_read(fixture.ux.UC_X86_REG_ESP)
        requests.append(dict(amount=machine.f(sp + 4), kind=machine.arg(1),
                             bypass_absorption=machine.arg(2), source=machine.arg(3), last_flag=machine.arg(4)))
        machine.ret(pop=20)

    m.put(damage_owner + 0x44, victim)
    m.put(damage_owner + 0x30, body)
    m.put(victim + 0x5c0, state)
    m.byte(state + 0x23, 1)
    m.put(hit + 0x40, 47)
    m.f32(hit + 0x168, 50)
    m.put(m.frame - 0xc4, hit)
    m.put(m.frame - 0xb34, damage_owner)
    m.put(m.frame - 0x98, body)
    m.stubs = {
        0x5f50: lambda machine: machine.ret(),
        0x2b89a0: lambda machine: machine.ret(),
        0x668740: lambda machine: machine.ret(pop=12),
        0x671540: lambda machine: machine.ret(effects),
        0x667ce0: record_request,
    }
    m.run(0x66ac09, allowed=[(0x66ac09, 0x66ace0), (0x693710, 0x693727)],
          stops=[0x66ace0], fragment=True)
    assert len(requests) == 1
    for field, expected in (('amount', 50), ('kind', 47), ('bypass_absorption', 0), ('source', body), ('last_flag', 0)):
        check('CircuitDamage common request ' + field, requests[0][field], expected)

    # The native routine runs through its ordinary gates and effect handling.
    # Only identity/notification services and the character ID lookup are fixtures.
    m.put(damage_owner + 0x48, effects)
    m.put(body + 0xd0, 7)
    for hp in (80, 30, 0):
        m.f32(victim + 0x48, hp)
        m.f32(effects + 0x1fc, 100)
        m.put(effects + 0x2fc, 1 << 9)
        m.stubs = {
            0x687f90: lambda machine: machine.ret(0),
            0x667b50: lambda machine: machine.ret(pop=8),
            0x6ee520: lambda machine: machine.ret(state),
        }
        m.run(0x667ce0, [struct.unpack('<I', struct.pack('<f', 50))[0], 47, 0, body, 0], ecx=damage_owner,
              allowed=[(0x667ce0, 0x6683f0), (0x693710, 0x693727), (0x639030, 0x639133)])
        check(f'Active effect 9 absorbs CircuitDamage at HP {hp}', m.f(victim + 0x48), hp)
        check(f'CircuitDamage effect-9 value after request at HP {hp}', m.f(effects + 0x1fc), 50 if hp > 0 else 100)

    # With bit 9 clear, the native subtraction does not consult the third flag.
    # Exercise its exact block, then the zero clamp and final HP store separately.
    for hp in (80, 50, 30):
        m.put(effects + 0x2fc, 0)
        m.put(m.frame - 0x1d8, damage_owner)
        m.f32(m.frame - 0x38, hp)
        m.f32(m.frame + 8, 50)
        m.byte(m.frame + 0x10, 0)
        m.stubs = {}
        m.run(0x667e08, allowed=[(0x667e08, 0x667e5c)], stops=[0x667e5c], fragment=True)
        check(f'Unshielded HP {hp} subtracts CircuitDamage 50', m.f(m.frame - 0x38), hp - 50)
        m.run(0x66816a, allowed=[(0x66816a, 0x668189)], stops=[0x668189, 0x66822d], fragment=True)
        check(f'Unshielded HP {hp} clamps at zero', m.f(m.frame - 0x38), max(0, hp - 50))
        m.run(0x66822d, allowed=[(0x66822d, 0x66824c)], stops=[0x66824c], fragment=True)
        check(f'Unshielded HP {hp} is stored after CircuitDamage', m.f(victim + 0x48), max(0, hp - 50))

    # Isolate the opposite branch as a negative control for the HP flag.
    m.f32(m.frame - 0x38, 80)
    m.f32(m.frame + 8, 50)
    m.byte(m.frame + 0x10, 1)
    m.stubs = {}
    m.run(0x667e3d, allowed=[(0x667e3d, 0x667e5c)], stops=[0x667e5c], fragment=True)
    check('Shared routine subtracts 50 when absorption bypass is one', m.f(m.frame - 0x38), 30)

    # Also run the full shared routine for ordinary unshielded victims. The
    # ancillary identity, service lookup and event delivery calls are fixtures;
    # all amount/HP branches, zero clamping and HP stores are original x86.
    def initialize_event(machine):
        machine.uc.mem_write(machine.ecx(), b'\0' * 0x18)
        machine.ret(machine.ecx())

    for hp in (80, 50, 30, 0):
        m.f32(victim + 0x48, hp)
        m.put(effects + 0x2fc, 0)
        m.stubs = {
            0x687f90: lambda machine: machine.ret(0),
            0x667b50: lambda machine: machine.ret(pop=8),
            0x6ee520: lambda machine: machine.ret(state),
            0x6713c0: lambda machine: machine.ret(0),
            0x2eef90: lambda machine: machine.ret(0),
            0x6f1740: lambda machine: machine.ret(pop=16),
            0x2b9240: lambda machine: machine.ret(state),
            0x42a6d0: lambda machine: machine.ret(pop=20),
            0x6e8540: lambda machine: machine.ret(7),
            0x668450: initialize_event,
            0x6f19b0: lambda machine: machine.ret(pop=8),
        }
        m.run(0x667ce0, [struct.unpack('<I', struct.pack('<f', 50))[0], 47, 0, body, 0], ecx=damage_owner,
              allowed=[(0x667ce0, 0x6683f0), (0x693710, 0x693727)])
        check(f'Full original shared routine changes unshielded HP {hp}', m.f(victim + 0x48), max(0, hp - 50))

    target = recover.HERE / 'output/circuit_checks.json'
    target.write_text(json.dumps(dict(image_sha256=image.sha256, requests=requests, cases=cases), indent=2) + '\n', 'utf-8')
    print(f'{len(cases)} bounded original CircuitDamage checks passed')


if __name__ == '__main__':
    main()
