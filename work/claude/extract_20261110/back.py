"""Backward slice helper through protector jump chains: starting at an instruction RVA, find the longest clean linear
block ending there, then the E8/E9 sources that jump to that block's start; repeat. usage: back.py RVA [depth]
Candidates only (a block start is chosen as the jump target that makes the block decode onto RVA)."""
import sys
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, capstone, numpy as np
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
BASE = 0x10000000
secs = [(s.VirtualAddress, s.get_data()) for s in pe.sections if s.Characteristics & 0x20000000]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
tgt = {}
for va, d in secs:
    a = np.frombuffer(d, dtype=np.uint8)
    for op in (0xE9, 0xE8):
        idx = np.nonzero(a[:-5] == op)[0]
        rel = a[idx+1].astype(np.uint32) | (a[idx+2].astype(np.uint32) << 8) | (a[idx+3].astype(np.uint32) << 16) | (a[idx+4].astype(np.uint32) << 24)
        dest = idx.astype(np.uint32) + np.uint32(va + 5) + rel
        for i, t in zip(idx.tolist(), dest.tolist()):
            if op == 0xE9: tgt.setdefault(t, []).append(va + i)
def read(rva, n):
    for va, d in secs:
        if va <= rva < va + len(d): return d[rva - va: rva - va + n]
    return b''
def block_into(rva):
    best = None
    for start in range(rva - 1, rva - 80, -1):
        if start not in tgt and start != rva: continue
        pos, ok, lines = start, False, []
        for i in md.disasm(read(start, rva - start + 16), BASE + start):
            if i.address - BASE == rva: ok = True; break
            if i.address - BASE > rva or i.mnemonic in ('jmp', 'ret', 'int3'): break
            lines.append(f"  {i.address - BASE:07x} {i.mnemonic} {i.op_str}")
        if ok: best = (start, lines)
    return best
rva = int(sys.argv[1], 16); depth = int(sys.argv[2]) if len(sys.argv) > 2 else 6
for _ in range(depth):
    b = block_into(rva)
    if not b:
        srcs = tgt.get(rva, [])
        print(f"{rva:07x}: no block; direct jump sources {[hex(s) for s in srcs[:5]]}")
        if len(srcs) != 1: break
        rva = srcs[0]; continue
    start, lines = b
    srcs = tgt.get(start, [])
    print(f"block {start:07x}..{rva:07x} <- {[hex(s) for s in srcs[:5]]}"); print("\n".join(lines))
    if len(srcs) != 1: break
    rva = srcs[0]
