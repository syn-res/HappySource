"""Linear disassembly of the analysis image with string annotation. usage: lin.py START_RVA LEN [grep]
Linear sweep from a chosen RVA: only valid if START is a real instruction boundary (stated in notes)."""
import sys, re
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, capstone
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
BASE = 0x10000000
def read(rva, n):
    for s in pe.sections:
        if s.VirtualAddress <= rva < s.VirtualAddress + s.SizeOfRawData:
            o = rva - s.VirtualAddress
            return s.get_data()[o:o + n]
    return b''
def cstr(va):
    d = read(va - BASE, 80).split(b'\0')[0]
    return d.decode('ascii') if len(d) >= 2 and all(32 <= c < 127 for c in d) else None
if __name__ == '__main__':
    start, n = int(sys.argv[1], 16), int(sys.argv[2], 16)
    pat = re.compile(sys.argv[3]) if len(sys.argv) > 3 else None
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    for i in md.disasm(read(start, n), BASE + start):
        note = ''
        for m in re.finditer(r'0x(1[01][0-9a-f]{6})', i.op_str):
            s = cstr(int(m.group(1), 16))
            if s: note = ' ; "' + s + '"'
        line = f"{i.address - BASE:07x} {i.mnemonic} {i.op_str}{note}"
        if not pat or pat.search(line): print(line)
