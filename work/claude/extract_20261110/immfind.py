"""Find 'push imm32' / 'mov [..], imm32' candidates for a constant in executable sections. usage: immfind.py HEX
Raw byte candidates; each must be confirmed from a real instruction entry before use."""
import sys, struct
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, capstone
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
val = int(sys.argv[1], 16); imm = struct.pack('<I', val)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for s in pe.sections:
    if not s.Characteristics & 0x20000000: continue
    d = s.get_data(); p = d.find(imm)
    while p >= 0:
        rva = s.VirtualAddress + p
        for back in (1, 2, 3, 4, 6, 7, 10):
            ins = next(md.disasm(d[p - back:p + 8], 0x10000000 + rva - back), None)
            if ins and ins.size == back + 4 and hex(val) in ins.op_str:
                print(f"{rva - back:07x} {ins.mnemonic} {ins.op_str}"); break
        p = d.find(imm, p + 1)
