"""Find raw occurrences of a 32-bit displacement in executable sections and decode the instruction ending with it.
usage: dispfind.py HEXDISP [lo hi]. Candidates only: overlap with other instructions is possible."""
import sys, struct
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, capstone
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
disp = struct.pack('<I', int(sys.argv[1], 16)); lo = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0
hi = int(sys.argv[3], 16) if len(sys.argv) > 3 else 1 << 32
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for s in pe.sections:
    if not s.Characteristics & 0x20000000: continue
    d = s.get_data(); p = d.find(disp)
    while p >= 0:
        rva = s.VirtualAddress + p
        if lo <= rva < hi:
            for back in range(2, 8):
                ins = next(md.disasm(d[p - back:p + 12], 0x10000000 + rva - back), None)
                if ins and ins.size >= back + 4 and sys.argv[1].lstrip('0x') in ins.op_str.replace('0x', ''):
                    print(f"{rva - back:07x} {ins.mnemonic} {ins.op_str}"); break
        p = d.find(disp, p + 1)
