"""Scan executable code for float loads of [reg+DISP] followed by a multiply with an absolute float constant.
Read-only research on Codex's analysis image. Usage: python scan_field.py 0x84 [window]"""
import re
import struct
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xref  # noqa: E402

disp = int(sys.argv[1], 16)
window = int(sys.argv[2]) if len(sys.argv) > 2 else 8
d = xref.data
pat = re.compile(rb"\xF3\x0F\x10[\x80-\xBF]" + re.escape(struct.pack("<I", disp)))  # movss xmm, [reg+disp32]
consts = Counter()
examples = {}
for lo, hi in xref.exec_ranges():
    for m in pat.finditer(d, lo, hi):
        rva = xref.off_to_rva(m.start())
        code = d[m.start():m.start() + window * 8]
        for ins in list(xref.md.disasm(code, xref.BASE + rva))[:window]:
            if ins.mnemonic in ("mulss", "divss") and "dword ptr [0x" in ins.op_str:
                va = int(re.search(r"\[0x([0-9a-f]+)\]", ins.op_str).group(1), 16)
                off = xref.rva_to_off(va - xref.BASE)
                if off is None:
                    continue
                val = struct.unpack_from("<f", d, off)[0]
                key = (ins.mnemonic, round(val, 5))
                consts[key] += 1
                examples.setdefault(key, rva)
for (op, val), n in consts.most_common(40):
    print(f"{n:5d}  {op} {val!r:>14}  e.g. RVA {examples[(op, val)]:#x}")
