"""Find native xrefs to the original SGFX movie API in the recovered PC 1.70 image.

This is a static, read-only analysis tool.  It hash-gates the canonical image via
stub_resolver.resolver.Image and reports only operand-confirmed references from
executable sections; raw byte coincidences are excluded.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
RESOLVER = ROOT / "work/codex/stub_resolver"
sys.path.insert(0, str(RESOLVER))

import resolver


DEFAULT_NAMES = [
    "SceneModeState",
    "SceneModeLabel",
    "SceneOpen",
    "setupMenu",
    "setupTitle",
    "setupStageSelect",
    "setupTagSelect",
    "callSubMenu",
    "selectListRBtn",
    "selectListLBtn",
    "selectBtn",
    "initMenu",
    "setBtnString",
    "setBtnInfo",
    "setBtnIcon",
    "setListInfo",
    "setListTitleString",
    "setKeyHelpString",
    "setHelpString",
    "setKanban2Sw",
    "setKanbanSw",
    "setNoticeString",
    "setNoticePictNum",
    "setNewsScrollSpeed",
    "changeControlFocus",
    "setBgObj",
    "setMenuName",
    "setNewsString",
    "openStageSelect",
    "gotoAndPlay",
]


def file_offset_to_rva(image: resolver.Image, offset: int) -> int | None:
    for section in image.sections:
        start = section.PointerToRawData
        end = start + section.SizeOfRawData
        if start <= offset < end:
            return section.VirtualAddress + offset - start
    return None


def string_locations(image: resolver.Image, text: str) -> list[int]:
    needle = text.encode("ascii") + b"\0"
    result: list[int] = []
    start = 0
    while True:
        offset = image.data.find(needle, start)
        if offset < 0:
            return result
        rva = file_offset_to_rva(image, offset)
        if rva is not None:
            result.append(rva)
        start = offset + 1


def operand_addresses(ins) -> set[int]:
    result: set[int] = set()
    for operand in ins.operands:
        if operand.type == resolver.cs.CS_OP_IMM:
            result.add(operand.imm & resolver.MASK)
        elif (
            operand.type == resolver.cs.CS_OP_MEM
            and not operand.mem.base
            and not operand.mem.index
            and not operand.mem.segment
        ):
            result.add(operand.mem.disp & resolver.MASK)
    return result


def confirmed_xrefs(image: resolver.Image, target_rva: int) -> list[dict]:
    target_va = image.base + target_rva
    needle = struct.pack("<I", target_va)
    rows: dict[int, dict] = {}
    for section in image.code:
        raw_start = section.PointerToRawData
        raw = image.data[raw_start : raw_start + section.SizeOfRawData]
        cursor = 0
        while True:
            found = raw.find(needle, cursor)
            if found < 0:
                break
            candidate_rva = section.VirtualAddress + found
            for back in range(0, 12):
                start_rva = candidate_rva - back
                try:
                    ins = image.instruction(start_rva)
                except ValueError:
                    ins = None
                if not ins:
                    continue
                end_rva = start_rva + ins.size
                if start_rva <= candidate_rva and candidate_rva + 4 <= end_rva:
                    if target_va in operand_addresses(ins):
                        rows[start_rva] = {
                            "rva": start_rva,
                            "va": image.base + start_rva,
                            "bytes": ins.bytes.hex(),
                            "instruction": f"{ins.mnemonic} {ins.op_str}".strip(),
                            "protector_section": image.protector(start_rva),
                        }
            cursor = found + 1
    return [rows[key] for key in sorted(rows)]


def raw_pointer_locations(image: resolver.Image, target_rva: int) -> list[dict]:
    needle = struct.pack("<I", image.base + target_rva)
    result: list[dict] = []
    cursor = 0
    while True:
        offset = image.data.find(needle, cursor)
        if offset < 0:
            return result
        rva = file_offset_to_rva(image, offset)
        if rva is not None:
            section = image.section(rva)
            result.append(
                {
                    "rva": rva,
                    "va": image.base + rva,
                    "section": section.Name.rstrip(b"\0").decode("ascii", "replace"),
                    "executable": bool(section.Characteristics & 0x20000000),
                    "writable": bool(section.Characteristics & 0x80000000),
                }
            )
        cursor = offset + 1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path)
    parser.add_argument("--target-rva", action="append", type=lambda value: int(value, 0), default=[])
    parser.add_argument("names", nargs="*", default=DEFAULT_NAMES)
    args = parser.parse_args()

    image = resolver.Image()
    report = {
        "image": str(image.path),
        "image_sha256": image.sha256,
        "image_base": image.base,
        "strings": [],
        "targets": [],
    }
    for name in args.names:
        locations = string_locations(image, name)
        report["strings"].append(
            {
                "name": name,
                "locations": [
                    {
                        "rva": rva,
                        "va": image.base + rva,
                        "xrefs": confirmed_xrefs(image, rva),
                    }
                    for rva in locations
                ],
            }
        )

    for target_rva in args.target_rva:
        report["targets"].append(
            {
                "rva": target_rva,
                "va": image.base + target_rva,
                "operand_xrefs": confirmed_xrefs(image, target_rva),
                "raw_pointer_locations": raw_pointer_locations(image, target_rva),
            }
        )

    payload = json.dumps(report, indent=2)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(payload + "\n", encoding="utf-8")
    print(payload)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
