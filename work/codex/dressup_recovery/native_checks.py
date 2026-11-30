"""Bounded execution of the original item writer with explicit host/service stubs.

This checks record serialization, not the behavior of the stubbed inventory or
Scaleform services. No client startup, DLLs, filesystem or network calls run.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import struct
import sys

import recover

sys.path.insert(0, str(recover.ROOT / "work/codex/unpack/static/deps"))
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn import x86_const as ux


def run_case(image, rarity, is_new, equipped):
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(image.base, (image.pe.OPTIONAL_HEADER.SizeOfImage + 4095) & ~4095)
    uc.mem_write(image.base, image.pe.get_memory_mapped_image())
    uc.mem_map(0, 4096)  # fs:[0] exception chain; no OS handler executes.
    region = 0x50000000
    uc.mem_map(region, 0x30000)
    stop, invoke = region + 0x100, region + 0x110
    record, seed, movie, iface, vtable = (region + n for n in (0x1000, 0x2000, 0x3000, 0x4000, 0x5000))
    item, stack = region + 0x6000, region + 0x2E000
    objects, userdata, writes = {n: {} for n in range(1, 5)}, {}, []
    # Original AS2 createElement supplies reserve.equip; acquire preserves the
    # nested object identities. The writer receives these pre-existing values.
    objects[3]["equip"] = dict(type=6, value=dict(object_id=4))
    state = dict(returned=False, instructions=0)

    def u32(addr):
        return int.from_bytes(uc.mem_read(addr, 4), "little")

    def put32(addr, value):
        uc.mem_write(addr, struct.pack("<I", value & 0xFFFFFFFF))

    def text_at(addr):
        result = bytearray()
        for n in range(256):
            byte = uc.mem_read(addr + n, 1)[0]
            if not byte:
                return result.decode("ascii")
            result.append(byte)
        raise AssertionError("Unterminated stub argument")

    def value_at(addr):
        kind = u32(addr + 4)
        assert kind in (0, 1, 2, 3, 6), (hex(addr), kind)
        if kind == 3:
            value = struct.unpack("<d", uc.mem_read(addr + 8, 8))[0]
        elif kind == 2:
            value = bool(uc.mem_read(addr + 8, 1)[0])
        elif kind == 6:
            value = dict(object_id=u32(addr + 8))
        else:
            value = None
        return dict(type=kind, value=value)

    def object_value(addr, obj):
        uc.mem_write(addr, struct.pack("<IIII", iface, 6, obj, 0))

    def return_stub(arg_bytes, result=1):
        sp = uc.reg_read(ux.UC_X86_REG_ESP)
        target = u32(sp)
        uc.reg_write(ux.UC_X86_REG_EAX, result)
        uc.reg_write(ux.UC_X86_REG_ESP, sp + 4 + arg_bytes)
        uc.reg_write(ux.UC_X86_REG_EIP, target)

    # Controlled fixtures for the services called by the writer. The three
    # equipped values are deliberately distinct to detect ordering errors.
    # A3BC50 supplies profileIndex (or -1); A3BCB0 supplies partIndex.
    getter_results = {0xA3B5E0: seed, 0xA3BC50: 17 if equipped else 0xFFFFFFFF,
                      0xA3B760: int(is_new), 0xA3BCB0: 3, 0xA3BC80: 29}
    ranges = ((0xCB1830, 0xCB2001), (0xCB20E0, 0xCB2143),
              (0xCB4460, 0xCB4476), (0xCB6050, 0xCB60F5))

    def hook(machine, address, size, user):
        state["instructions"] += 1
        if address == stop:
            state["returned"] = True
            machine.emu_stop()
            return
        offset = address - image.base
        sp = machine.reg_read(ux.UC_X86_REG_ESP)
        if address == invoke:
            assert text_at(u32(sp + 4)) == "Gemini.Inventory.ItemTab.elementPool.acquire"
            assert u32(sp + 12) == u32(sp + 16) == 0
            object_value(u32(sp + 8), 1)
            return_stub(16)
        elif offset in getter_results:
            assert machine.reg_read(ux.UC_X86_REG_ECX) == item
            return_stub(0, getter_results[offset])
        elif offset == 0xF2E560:
            obj, name, value, display = (u32(sp + n) for n in (4, 8, 12, 16))
            assert obj in objects and display == 0
            key = text_at(name)
            objects[obj][key] = value_at(value)
            writes.append(dict(object_id=obj, member=key, value=value_at(value)))
            return_stub(16)
        elif offset == 0xF2E020:
            obj, data, display = (u32(sp + n) for n in (4, 8, 12))
            assert obj == 2 and data == record and display == 0
            userdata[obj] = data
            return_stub(12)
        elif not any(lo <= offset < hi for lo, hi in ranges):
            raise AssertionError(f"Unexpected native transfer {address:#x}")

    for n in range(4):
        object_value(record + 0x20 + n * 0x10, n + 1)
    # Both branches must replace a previously equipped item.
    put32(record + 0x78, 1)
    put32(seed + 0x190, rarity)
    put32(movie, vtable)
    put32(vtable + 0x5C, invoke)
    uc.mem_write(stack, struct.pack("<IIII", stop, movie, item, 0))
    uc.reg_write(ux.UC_X86_REG_ESP, stack)
    uc.reg_write(ux.UC_X86_REG_ECX, record)
    uc.reg_write(ux.UC_X86_REG_EFLAGS, 2)
    uc.hook_add(UC_HOOK_CODE, hook)
    uc.emu_start(image.base + 0xCB1830, 0, count=3000)
    assert state["returned"] and uc.reg_read(ux.UC_X86_REG_ESP) == stack + 16
    assert objects[1]["isNew"] == dict(type=2, value=is_new)
    assert objects[1]["rare"] == dict(type=3, value=rarity)
    assert objects[1]["value"] == dict(type=6, value=dict(object_id=2))
    assert objects[1]["reserve"] == dict(type=6, value=dict(object_id=3))
    assert userdata == {2: record} and u32(record + 0x18) == item
    if equipped:
        assert objects[1]["equip"] == dict(type=6, value=dict(object_id=4))
        # Actual tuple constructor executes: original reverse tuple storage is
        # what establishes profileIndex/set/partIndex, rather than a stub.
        assert objects[4] == {"profileIndex": dict(type=3, value=17),
                              "set": dict(type=3, value=29),
                              "partIndex": dict(type=3, value=3)}, objects[4]
    else:
        assert objects[1]["equip"] == dict(type=0, value=None)
        assert u32(record + 0x78) == 0
    assert u32(record + 0x70) == u32(record + 0x74) == int(equipped)
    return dict(rarity=rarity, is_new=is_new, equipped=equipped,
                instructions=state["instructions"], writes=writes, passed=True)


def main():
    image = recover.resolver.Image()
    cases = [run_case(image, rare, new, equip)
             for rare in (0, 1, 4) for new in (False, True) for equip in (False, True)]
    report = dict(image_sha256=image.sha256,
                  harness_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                  entry_rva="0xCB1830", passed=len(cases), cases=cases,
                  stubs=["Inventory seed/new/equipment accessors (controlled fixtures)",
                         "Scaleform Invoke/acquire, SetMember, SetUserData"],
                  limitations=["Checks the original item writer and tuple constructors only.",
                               "The supplied accessors and GFx object services are stubs.",
                               "Does not test native service success, UI rendering, runtime integration or the original client.",
                               "Unexpected transfers fail; each case is bounded to 3000 instructions."])
    (recover.HERE / "output/native_execution.json").write_text(json.dumps(report, indent=2) + "\n", "utf-8")
    print(f"Original item writer: {len(cases)}/{len(cases)} bounded cases passed (explicit service stubs).")


if __name__ == "__main__":
    main()
