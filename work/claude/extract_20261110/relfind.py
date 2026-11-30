"""Find E8/E9 rel32 (call/jmp) candidates targeting an RVA in executable sections. usage: relfind.py RVA...
Raw candidates (vectorised scan); confirm each from a real instruction entry."""
import sys
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, numpy as np
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
targets = [int(a, 16) for a in sys.argv[1:]]
for s in pe.sections:
    if not s.Characteristics & 0x20000000: continue
    d = np.frombuffer(s.get_data(), dtype=np.uint8)
    for op in (0xE8, 0xE9):
        idx = np.nonzero(d[:-5] == op)[0]
        rel = (d[idx + 1].astype(np.uint32) | (d[idx + 2].astype(np.uint32) << 8) | (d[idx + 3].astype(np.uint32) << 16)
               | (d[idx + 4].astype(np.uint32) << 24))
        dest = (idx.astype(np.uint32) + np.uint32(s.VirtualAddress + 5) + rel)
        for t in targets:
            for i in idx[dest == np.uint32(t)]:
                print(f"{t:07x} <- {s.VirtualAddress + int(i):07x} {'call' if op == 0xE8 else 'jmp'}")
