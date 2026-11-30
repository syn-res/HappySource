"""Find short code windows that read all of the given small displacements from one base register (candidate
struct consumers). usage: fieldwin.py DISP,DISP,... [window_bytes]"""
import sys, re
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, capstone
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
want = [int(x, 16) for x in sys.argv[1].split(',')]; win = int(sys.argv[2]) if len(sys.argv) > 2 else 160
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for s in pe.sections:
    if not s.Characteristics & 0x20000000: continue
    d = s.get_data(); va = s.VirtualAddress
    first = want[0]
    for p in range(len(d) - 8):
        if d[p] != first: continue
        block = d[max(0, p - 4):p + win]
        txt = ' '.join(f'{i.mnemonic} {i.op_str}' for i in md.disasm(block, 0))
        regs = re.findall(r'\[(e[a-ds][xip]) \+ (0x[0-9a-f]+)\]', txt)
        by = {}
        for r, o in regs: by.setdefault(r, set()).add(int(o, 16))
        if any(all(w in v for w in want) for v in by.values()):
            print(f"{va + p - 4:07x}")
