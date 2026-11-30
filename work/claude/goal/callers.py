"""Find a function's start (push ebp; mov ebp, esp) before RVA and list rel32 call sites to it, with the
instructions after each call. Read-only. Usage: python callers.py RVA_INSIDE [after]"""
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xref  # noqa: E402

inside = int(sys.argv[1], 16)
after = int(sys.argv[2]) if len(sys.argv) > 2 else 8
d = xref.data
off = xref.rva_to_off(inside)
start_off = d.rfind(b"\x55\x8b\xec", off - 0x400, off + 1)
start = xref.off_to_rva(start_off)
print(f"function start RVA {start:#x}")
print(xref.dis(start, 14))
callers = []
for lo, hi in xref.exec_ranges():
    pos = d.find(b"\xe8", lo, hi)
    while 0 <= pos < hi - 5:
        rel = struct.unpack_from("<i", d, pos + 1)[0]
        src = xref.off_to_rva(pos)
        if src is not None and src + 5 + rel == start:
            callers.append(src)
        pos = d.find(b"\xe8", pos + 1, hi)
print(f"{len(callers)} call sites")
for c in callers[:40]:
    o = xref.rva_to_off(c)
    ins = list(xref.md.disasm(d[o:o + after * 8], xref.BASE + c))[:after]
    print(f"{c:#x}: " + " | ".join(f"{i.mnemonic} {i.op_str}" for i in ins))
    for i in ins:
        for m in re.finditer(r"\[0x([0-9a-f]{8})\]", i.op_str):
            va = int(m.group(1), 16)
            co = xref.rva_to_off(va - xref.BASE)
            if co is not None:
                print(f"      const {va:#x} = {struct.unpack_from('<f', d, co)[0]!r}")
