"""Decoded candidates of instructions with an 8-bit displacement DISP (e.g. [reg+0x50]) in an RVA range.
usage: d8find.py DISP LO HI [regex]. Candidates: each is decoded at the byte two/three before the displacement."""
import sys, re
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, capstone
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
disp = int(sys.argv[1], 16); lo, hi = int(sys.argv[2], 16), int(sys.argv[3], 16)
pat = re.compile(sys.argv[4]) if len(sys.argv) > 4 else None
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
tag = f'+ {hex(disp)}]'
for s in pe.sections:
    if not s.Characteristics & 0x20000000: continue
    d = s.get_data(); va = s.VirtualAddress
    a, b = max(lo - va, 2), min(hi - va, len(d))
    for p in range(a, b):
        if d[p] != disp: continue
        for back in (2, 3):
            ins = next(md.disasm(d[p - back:p + 8], 0x10000000 + va + p - back), None)
            if ins and tag in ins.op_str and ins.size >= back + 1:
                line = f"{va + p - back:07x} {ins.mnemonic} {ins.op_str}"
                if not pat or pat.search(line): print(line)
                break
