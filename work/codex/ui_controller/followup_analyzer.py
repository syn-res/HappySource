"""Reproduce the second-pass native UI-controller evidence.

The tool is static and read-only. It hash-gates the canonical PC 1.70 analysis
image through stub_resolver.resolver.Image, maps the two setupMenu virtual slots
for every known controller vftable, and finds exact rel32 calls to selected
helpers in executable sections.
"""
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "work/codex/stub_resolver"))

import resolver


def u32(image: resolver.Image, rva: int) -> int:
    return struct.unpack("<I", image.read(rva, 4))[0]


def vtable_length(image: resolver.Image, table_rva: int, limit: int = 256) -> int:
    for slot in range(limit):
        target = u32(image, table_rva + slot * 4) - image.base
        if not image.executable(target):
            return slot
    return limit


def rel32_transfers(image: resolver.Image, target_rva: int, opcode: int) -> list[int]:
    mnemonic = {0xE8: "call", 0xE9: "jmp"}[opcode]
    result: list[int] = []
    for section in image.code:
        begin = section.VirtualAddress
        raw = image.read(begin, section.SizeOfRawData)
        for offset, byte in enumerate(raw[:-4]):
            if byte != opcode:
                continue
            displacement = struct.unpack_from("<i", raw, offset + 1)[0]
            source = begin + offset
            if (source + 5 + displacement) & 0xFFFFFFFF != target_rva:
                continue
            ins = image.instruction(source)
            if ins and ins.mnemonic == mnemonic and ins.size == 5:
                result.append(source)
    return result


def rel32_calls(image: resolver.Image, target_rva: int) -> list[int]:
    return rel32_transfers(image, target_rva, 0xE8)


def incoming_edges(image: resolver.Image, target_rva: int) -> dict:
    target_va = image.base + target_rva
    push = struct.pack("<BI", 0x68, target_va)
    pushes = []
    for section in image.code:
        raw = image.read(section.VirtualAddress, section.SizeOfRawData)
        cursor = 0
        while True:
            index = raw.find(push, cursor)
            if index < 0:
                break
            source = section.VirtualAddress + index
            ins = image.instruction(source)
            if ins and ins.mnemonic == "push" and ins.size == 5:
                pushes.append(source)
            cursor = index + 1
    return {
        "direct_jumps": [f"0x{rva:X}" for rva in rel32_transfers(image, target_rva, 0xE9)],
        "direct_calls": [f"0x{rva:X}" for rva in rel32_calls(image, target_rva)],
        "immediate_pushes": [f"0x{rva:X}" for rva in pushes],
    }


def ascii_at_va(image: resolver.Image, va: int, limit: int = 80) -> str | None:
    rva = va - image.base
    try:
        raw = image.read(rva, limit).split(b"\0", 1)[0]
    except ValueError:
        return None
    if not raw or any(byte < 32 or byte >= 127 for byte in raw):
        return None
    return raw.decode("ascii")


def linear_dump(image: resolver.Image, start_rva: int, size: int) -> str:
    lines = [
        f"Image SHA256: {image.sha256}",
        f"Linear disassembly RVA {start_rva:#x}..{start_rva + size:#x}; control flow is not followed.",
    ]
    for ins in image.md.disasm(image.read(start_rva, size), image.base + start_rva):
        annotations = []
        for operand in ins.operands:
            if operand.type == 2:  # X86_OP_IMM
                text = ascii_at_va(image, operand.imm)
                if text:
                    annotations.append(repr(text))
        suffix = f" ; {', '.join(annotations)}" if annotations else ""
        lines.append(
            f"{ins.address - image.base:08x}: {bytes(ins.bytes).hex():<30} "
            f"{ins.mnemonic:<8} {ins.op_str}{suffix}"
        )
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    image = resolver.Image()
    vtable_source = json.loads((HERE / "setup_menu_vtables.json").read_text(encoding="utf-8"))
    tables = []
    for source in vtable_source["vtables"]:
        table_rva = source["vftable_rva"]
        count = vtable_length(image, table_rva)
        slots = {}
        for byte_offset in (0x8C, 0x90):
            slot = byte_offset // 4
            if slot >= count:
                slots[f"0x{byte_offset:X}"] = None
                continue
            target_va = u32(image, table_rva + byte_offset)
            slots[f"0x{byte_offset:X}"] = {
                "slot": slot,
                "target_rva": target_va - image.base,
                "target_va": target_va,
            }
        descriptor_slots = {}
        for byte_offset in range(0x24, 0x38, 4):
            slot = byte_offset // 4
            target_va = u32(image, table_rva + byte_offset)
            descriptor_slots[f"0x{byte_offset:X}"] = {
                "slot": slot,
                "target_rva": target_va - image.base,
                "target_va": target_va,
            }
        tables.append(
            {
                "vftable_rva": table_rva,
                "setup_menu_slot": source["slot"],
                "slot_count": count,
                "descriptor_setup_targets": descriptor_slots,
                "post_setup_targets": slots,
            }
        )

    report = {
        "image_sha256": image.sha256,
        "setup_menu_vtables": tables,
        "post_setup_target_counts": {
            key: dict(
                Counter(
                    f"0x{row['post_setup_targets'][key]['target_rva']:X}"
                    for row in tables
                    if row["post_setup_targets"][key] is not None
                )
            )
            for key in ("0x8C", "0x90")
        },
        "descriptor_setup_target_counts": {
            key: dict(
                Counter(
                    f"0x{row['descriptor_setup_targets'][key]['target_rva']:X}"
                    for row in tables
                )
            )
            for key in ("0x24", "0x28", "0x2C", "0x30", "0x34")
        },
        "direct_rel32_calls": {
            "0xDBEF00": [f"0x{rva:X}" for rva in rel32_calls(image, 0xDBEF00)],
            "0xDBE5B0": [f"0x{rva:X}" for rva in rel32_calls(image, 0xDBE5B0)],
        },
        "case_1_movie_contract": {
            "argument_type": 2,
            "argument_payload": 0,
            "first_method": "dispKanbanPict",
            "first_method_reference_rva": 0x284EF58,
            "second_method": "closeScene",
            "second_method_reference_rva": 0x289808A,
        },
        "protected_movie_xref_ingress": {
            f"0x{target:X}": incoming_edges(image, target)
            for target in (
                0x2A6D3FF,
                0x2E9DD23,
                0x2AD6A10,
                0x2AE3484,
                0x29A2AF1,
                0x2A9D51C,
                0x287266,
                0xEC5736,
            )
        },
    }
    payload = json.dumps(report, indent=2)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(payload + "\n", encoding="utf-8")
    (args.out.parent / "helper_dbe5b0_linear.txt").write_text(
        linear_dump(image, 0xDBE5B0, 0x46B), encoding="utf-8"
    )
    print(payload)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
