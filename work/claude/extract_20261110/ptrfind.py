"""Find 32-bit pointer cells / immediates equal to an RVA anywhere in the image. usage: ptrfind.py RVA..."""
import sys, struct
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
for a in sys.argv[1:]:
    v = struct.pack('<I', 0x10000000 + int(a, 16))
    for s in pe.sections:
        d = s.get_data(); p = d.find(v)
        while p >= 0:
            print(a, f"{s.VirtualAddress + p:07x}", s.Name.rstrip(b'\0').decode(), 'exec' if s.Characteristics & 0x20000000 else 'data')
            p = d.find(v, p + 1)
