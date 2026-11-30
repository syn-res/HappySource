"""Dump a bounded DLL code span without loading or executing the library."""
from pathlib import Path
import hashlib
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "work/codex/unpack/deps"))
import capstone
import pefile

label, file, start, size = sys.argv[1:]
raw = Path(file).read_bytes()
pe = pefile.PE(data=raw)
base = pe.OPTIONAL_HEADER.ImageBase
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.detail = True
out = [f"SHA256 {hashlib.sha256(raw).hexdigest()} base {base:#x}"]
imports = {entry.address: entry.name.decode(errors="replace") if entry.name else str(entry.ordinal)
           for module in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []) for entry in module.imports}
for ins in md.disasm(pe.get_data(int(start, 0), int(size, 0)), base + int(start, 0)):
    notes = []
    for operand in ins.operands:
        addr = operand.imm if operand.type == capstone.x86.X86_OP_IMM else operand.mem.disp if operand.type == capstone.x86.X86_OP_MEM else 0
        if addr in imports:
            notes.append(imports[addr])
        if base <= addr < base + pe.OPTIONAL_HEADER.SizeOfImage:
            text = pe.get_data(addr - base, 150).split(b"\0")[0]
            if len(text) >= 4 and all(32 <= c < 127 for c in text):
                notes.append(repr(text.decode()))
    out.append(f"{ins.address - base:08x}: {ins.mnemonic:9} {ins.op_str}" + (" ; " + " | ".join(notes) if notes else ""))
target = Path(__file__).resolve().parent / "output" / (label + ".asm")
target.write_text("\n".join(out) + "\n", encoding="utf-8")
print(target, len(out) - 1, "instructions")
