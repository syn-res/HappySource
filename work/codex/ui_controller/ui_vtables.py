"""Identify MSVC x86 vftables that contain a selected recovered function."""
from __future__ import annotations

import argparse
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


def cstring(image: resolver.Image, rva: int, limit: int = 256) -> str | None:
    try:
        raw = image.read(rva, limit).split(b"\0", 1)[0]
    except ValueError:
        return None
    if not raw or any(byte < 32 or byte >= 127 for byte in raw):
        return None
    return raw.decode("ascii")


def pointer_locations(image: resolver.Image, target_rva: int) -> list[int]:
    needle = struct.pack("<I", image.base + target_rva)
    result: list[int] = []
    cursor = 0
    while True:
        offset = image.data.find(needle, cursor)
        if offset < 0:
            return result
        for section in image.sections:
            begin = section.PointerToRawData
            end = begin + section.SizeOfRawData
            if begin <= offset < end:
                result.append(section.VirtualAddress + offset - begin)
                break
        cursor = offset + 1


def class_name(image: resolver.Image, table_rva: int) -> dict:
    result = {"complete_object_locator_rva": None, "type_descriptor_rva": None, "class_name": None}
    try:
        col_va = u32(image, table_rva - 4)
        col_rva = col_va - image.base
        signature, _, _, type_va, _ = struct.unpack("<IIIII", image.read(col_rva, 20))
        if signature not in (0, 1):
            return result
        type_rva = type_va - image.base
        name = cstring(image, type_rva + 8)
        if not name or not name.startswith(".?"):
            return result
        result.update(
            complete_object_locator_rva=col_rva,
            type_descriptor_rva=type_rva,
            class_name=name,
        )
    except (ValueError, struct.error):
        pass
    return result


def find_table_start(image: resolver.Image, location_rva: int) -> int | None:
    # A vftable is a contiguous run of executable VAs. RTTI may be stripped.
    current = location_rva
    for _ in range(256):
        previous = current - 4
        try:
            value = u32(image, previous)
        except ValueError:
            return None
        if image.executable(value - image.base):
            current = previous
            continue
        return current
    return None


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("target_rva", type=lambda value: int(value, 0))
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    image = resolver.Image()
    rows = []
    for location in pointer_locations(image, args.target_rva):
        section = image.section(location)
        if not section or section.Characteristics & 0x20000000:
            continue
        table = find_table_start(image, location)
        if table is None:
            continue
        info = class_name(image, table)
        rows.append(
            {
                "pointer_rva": location,
                "vftable_rva": table,
                "slot": (location - table) // 4,
                **info,
            }
        )
    report = {
        "image_sha256": image.sha256,
        "target_rva": args.target_rva,
        "target_va": image.base + args.target_rva,
        "vtables": rows,
    }
    payload = json.dumps(report, indent=2)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(payload + "\n", encoding="utf-8")
    print(payload)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
