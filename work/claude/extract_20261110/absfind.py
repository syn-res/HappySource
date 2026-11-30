"""Instructions that reference an absolute data address (raw candidates, decoded). usage: absfind.py RVA [maxback]"""
import sys, struct
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, capstone
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
va = 0x10000000 + int(sys.argv[1], 16); pat = struct.pack('<I', va)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for s in pe.sections:
    if not s.Characteristics & 0x20000000: continue
    d = s.get_data(); p = d.find(pat)
    while p >= 0:
        rva = s.VirtualAddress + p
        for back in (4, 2, 3, 1, 5, 6):
            ins = next(md.disasm(d[p - back:p + 12], 0x10000000 + rva - back), None)
            if ins and back + 4 <= ins.size and hex(va) in ins.op_str:
                print(f"{rva - back:07x} {ins.mnemonic} {ins.op_str}"); break
        p = d.find(pat, p + 1)
