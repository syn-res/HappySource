"""Read-only LauncherDll string references and disassembly, with file hashes."""
from pathlib import Path
import hashlib
import json
import re
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "work/codex/unpack/deps"))

import capstone
import pefile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
OUT = HERE / "output"


def inspect(path, label):
    raw = path.read_bytes()
    pe = pefile.PE(data=raw)
    base = pe.OPTIONAL_HEADER.ImageBase
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.skipdata = True
    strings = []
    for match in re.finditer(rb"[\x20-\x7e]{8,}\x00", raw):
        text = match.group()[:-1].decode("ascii")
        if re.search(r"fps60|tick.fix|IsEverySec|bot.scheduler|rule.slot|phase.check|real.time.split|logic.steps|knock|respawn", text, re.I):
            rva = pe.get_rva_from_offset(match.start())
            pointers = []
            for section in pe.sections:
                if not section.Characteristics & 0x20000000:
                    continue
                data = section.get_data()
                pattern = struct.pack("<I", base + rva)
                pointers.extend(section.VirtualAddress + m.start() for m in re.finditer(re.escape(pattern), data))
            strings.append(dict(rva=hex(rva), text=text, operands=[hex(p) for p in pointers]))
    report = dict(path=str(path), sha256=hashlib.sha256(raw).hexdigest(), base=hex(base), strings=strings)
    (OUT / (label + ".json")).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    rows = []
    for section in pe.sections:
        if section.Characteristics & 0x20000000:
            rows.extend(md.disasm_lite(section.get_data(), base + section.VirtualAddress))
    lines = []
    for entry in strings:
        for pointer in entry["operands"]:
            address = base + int(pointer, 16)
            indices = [i for i, (at, size, _, _) in enumerate(rows) if at <= address < at + size]
            for i in indices:
                lines.append("\nSTRING " + entry["text"])
                for at, size, mnemonic, operands in rows[max(0, i - 30):i + 40]:
                    lines.append(f"{at - base:08x}: {mnemonic:9} {operands}")
    (OUT / (label + ".asm")).write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(label, report["sha256"], "base", hex(base), "instructions", len(rows))
    for entry in strings:
        print(entry["rva"], entry["text"], entry["operands"])


inspect(ROOT / "LauncherDll.dll", "dll_project")
revival = Path("D:/HappyClone/Happy Wars/LauncherDll.dll")
if revival.exists():
    inspect(revival, "dll_revival")
