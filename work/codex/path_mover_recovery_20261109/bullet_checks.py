"""Bounded original hit-registration and per-target rehit-counter checks.

These prove update counts, not the engine's update frequency in seconds.
"""
import json
import math
import struct

from native_checks import fixture, recover


def main():
    image = recover.resolver.Image()
    m = fixture.Machine(image)
    bullet, target, definition = m.record, m.owner, m.context
    cases = []

    def check(name, actual, expected):
        assert math.isclose(actual, expected, rel_tol=1e-6, abs_tol=1e-6), (name, actual, expected)
        cases.append(dict(name=name, actual=actual, expected=expected))

    def counter(slot):
        return struct.unpack('<H', m.uc.mem_read(bullet + 0x1a4 + 2 * slot, 2))[0]

    def put_counter(slot, value):
        m.uc.mem_write(bullet + 0x1a4 + 2 * slot, struct.pack('<H', value))

    m.put(m.frame + 0xc, definition)
    m.put(m.frame - 0x14, bullet)
    m.put(m.frame - 0x3c, 3)
    m.put(m.frame - 0x10, 7)
    m.put(m.frame + 0x10, 2)
    m.put(m.frame + 0x18, target)
    m.put(m.frame + 0x1c, 31)
    m.put(definition + 0x114, 90)
    m.f32(definition + 0x110, 999999)
    m.run(0x34877b, allowed=[(0x34877b, 0x34882d)], stops=[0x34882d], fragment=True)
    check('Registration copies interval without converting it', m.u32(bullet + 0x30), 90)
    check('Registration copies floating lifetime', m.f(bullet + 0x28), 999999)
    check('Registration resets elapsed lifetime', m.f(bullet + 0x24), 0)
    check('Registration resets global repeat counter', m.u32(bullet + 0x2c), 0)
    check('Registration retains original definition pointer', m.u32(bullet + 0x108), definition)
    check('Registration sets definition kind one', m.u32(bullet + 0x104), 1)

    # This original collision block uses ESP-relative locals, rather than EBP.
    def store_interval(slot, interval):
        m.put(m.stack + 0x3470, bullet)
        m.put(m.stack + 0xd0c, slot)
        m.put(definition + 0x114, interval)
        m.run(0x348203, allowed=[(0x348203, 0x3482e0)], stops=[0x3482e0], fragment=True)

    for interval in (0, 1, 90, 255, 256, 511):
        put_counter(9, 123)
        store_interval(3, interval)
        check(f'Per-target interval {interval} becomes twice its low byte', counter(3), 2 * (interval & 255))
        check(f'Writing target 3 at interval {interval} preserves target 9', counter(9), 123)

    def target_gate(slot):
        m.put(m.stack + 0x3470, bullet)
        m.put(m.stack + 0x3474, target)
        m.put(target + 0x34, 4)
        m.put(target + 0x2e0, slot)
        m.put(m.stack + 0x34a0, 0)
        m.run(0x347203, allowed=[(0x347203, 0x34726c)], stops=[0x34726c, 0x348454], fragment=True)
        return m.u32(m.stack + 0x34a0) == 0xffffffff

    store_interval(3, 90)
    put_counter(9, 0)
    check('A target with a positive counter is rejected', target_gate(3), True)
    check('A different target with zero counter remains eligible', target_gate(9), False)

    # The complete original virtual update has no external calls. Counters are
    # decremented once per invocation even when the elapsed-time argument is zero.
    m.f32(bullet + 0x28, 0)
    m.put(bullet + 0x38, 0)
    m.put(bullet + 0x30, 90)
    m.put(bullet + 0x2c, 0)
    m.f32(bullet + 0x24, 0)

    def update(dt):
        m.run(0x348db0, [struct.unpack('<I', struct.pack('<f', dt))[0]], ecx=bullet,
              allowed=[(0x348db0, 0x348ea5)])

    update(0)
    check('Zero-delta update still decrements per-target counter', counter(3), 179)
    check('Zero-delta update increments global repeat counter', m.u32(bullet + 0x2c), 1)
    check('Zero-delta update leaves elapsed lifetime unchanged', m.f(bullet + 0x24), 0)
    update(10)
    check('Ten-second delta still decrements target counter only once', counter(3), 178)
    check('Elapsed lifetime independently adds the delta', m.f(bullet + 0x24), 10)
    for _ in range(177):
        update(1 / 60)
    check('Target remains blocked after 179 updates', counter(3), 1)
    check('Gate rejects target after 179 updates', target_gate(3), True)
    update(1 / 60)
    check('Target counter reaches zero after 180 updates', counter(3), 0)
    check('Gate permits target after 180 updates', target_gate(3), False)
    update(1 / 60)
    check('Zero target counter does not underflow', counter(3), 0)

    (recover.HERE / 'output/bullet_checks.json').write_text(json.dumps(
        dict(image_sha256=image.sha256, cases=cases), indent=2) + '\n', 'utf-8')
    print(f'{len(cases)} bounded original hit-repeat checks passed')


if __name__ == '__main__':
    main()
