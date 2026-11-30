"""Extract callback pairs and literal tables directly from the hash-gated image."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import struct

import recover


def cstring(image, rva, limit=256):
    data = image.read(rva, limit)
    if b"\0" not in data:
        raise ValueError(f"No bounded string terminator at {rva:#x}")
    return data.split(b"\0", 1)[0].decode("ascii")


def callback_pairs(image, entry):
    trace = recover.resolver.walk(image, entry, 1000, cfg=True)
    stores = {}
    for row in trace["instructions"]:
        ins = image.instruction(row["rva"])
        if ins.mnemonic != "mov" or len(ins.operands) != 2:
            continue
        dst, src = ins.operands
        cs = recover.resolver.cs
        if (dst.type == cs.CS_OP_MEM and dst.mem.base == cs.x86.X86_REG_EBP
                and src.type == cs.CS_OP_IMM):
            stores.setdefault(dst.mem.disp, []).append((src.imm & 0xFFFFFFFF, ins.address - image.base))
    result = []
    for disp, values in stores.items():
        for value, reference in values:
            try:
                name = cstring(image, value - image.base)
            except (ValueError, UnicodeError):
                continue
            if not name.startswith("_root."):
                continue
            targets = [(v, rva) for v, rva in stores.get(disp + 4, [])
                       if image.executable(v - image.base)]
            if len(targets) != 1:
                raise ValueError(f"Ambiguous callback pair for {name}: {targets}")
            target, target_reference = targets[0]
            result.append(dict(path=name, target_rva=hex(target - image.base),
                               name_store_rva=hex(reference),
                               target_store_rva=hex(target_reference),
                               stack_offset=disp))
    return sorted(result, key=lambda row: row["stack_offset"])


def extract(image):
    pointers = struct.unpack("<5I", image.read(0x1693BAC, 20))
    return dict(
        image_sha256=image.sha256, image_base=hex(image.base),
        tool_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        callbacks={"custom": callback_pairs(image, 0xC9C47E),
                   "custom_job": callback_pairs(image, 0x2948E64),
                   "inventory": callback_pairs(image, 0x2E8F8FC)},
        tab_names=[dict(partIndex=n, name=cstring(image, p - image.base))
                   for n, p in enumerate(pointers)],
        tab_name_table_rva="0x1693BAC",
        category_table_rva="0x13F4858",
        category_rows=[dict(jobStyle=n, movie_tag=tag,
                            values=list(struct.unpack("<5i", image.read(0x13F4858 + n * 20, 20))))
                       for n, tag in enumerate(("warrior", "berserker", "cleric", "engineer", "mage", "sylph"))],
        minimum_rows=struct.unpack("<I", image.read(0x13EB41C, 4))[0],
        minimum_rows_rva="0x13EB41C", columns=5,
        tab_members={"partIndex": "Number", "elements": "Array<Array<Element>>",
                     "profileIndex": "Number", "set": "Number", "category": "Number", "jobStyle": "Number"},
        element_members={"isNew": "Boolean", "rare": "Number", "value": "Object with host identity",
                         "reserve": "Object containing equip", "equip": "Object or undefined"},
        equip_members={"profileIndex": "Number", "set": "Number", "partIndex": "Number"},
        item_writer_rva="0xCB1830", tab_writer_rva="0xCBD4E0",
        stat_initialize=dict(method="_root.initialize", call_rva="0xD2AF5F",
                             arguments=[dict(name=name, gfx_type=kind) for name, kind in (
                                 ("name", 5), ("currentJob", 3), ("totalRank", 3), ("rankLeague", 3),
                                 ("jobMask", 3), ("dispFlag", 2), ("textureId", 3), ("inputBack", 2))]),
        save_completed=dict(callback_rva="0xCBBF90", method="_global.machine.processEvent",
                            argument=cstring(image, 0x13E74CC), format=cstring(image, 0x139C1CC)),
        limitations=["Callback names and targets are paired by adjacent native EBP table slots.",
                     "Member descriptions combine the documented native writer and original movie evidence.",
                     "This file is a contract/evidence export, not a serialized native inventory or runtime adapter."])


def main():
    report = extract(recover.resolver.Image())
    (recover.HERE / "output/contract.json").write_text(json.dumps(report, indent=2) + "\n", "utf-8")
    print("Native callback pairs:", {k: len(v) for k, v in report["callbacks"].items()})
    print("Tab order:", [row["name"] for row in report["tab_names"]])
    print("Save completion:", report["save_completed"])


if __name__ == "__main__":
    main()
