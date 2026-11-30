"""All raw control-transfer candidates to an RVA: E8/E9 rel32, 0F 8x rel32 (jcc), EB/7x rel8, push imm32 (push-ret),
mov [..], imm32 / pointer cells. usage: xfind.py RVA..."""
import sys, struct
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile, numpy as np
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
for a in sys.argv[1:]:
    t = int(a, 16)
    for s in pe.sections:
        ex = bool(s.Characteristics & 0x20000000)
        d = np.frombuffer(s.get_data(), dtype=np.uint8); va = s.VirtualAddress
        if ex:
            v = d[:-3].astype(np.uint32) | (d[1:-2].astype(np.uint32) << 8) | (d[2:-1].astype(np.uint32) << 16) | (d[3:].astype(np.uint32) << 24)
            pos = np.arange(len(v), dtype=np.uint32) + np.uint32(va)
            hit = np.nonzero(pos + np.uint32(4) + v == np.uint32(t))[0]
            for i in hit.tolist():
                op = int(d[i - 1]); op2 = int(d[i - 2]) if i > 1 else 0
                kind = {0xE8: 'call', 0xE9: 'jmp'}.get(op) or (f'jcc(0f {op:02x})' if op2 == 0x0F and 0x80 <= op <= 0x8F else None)
                if kind: print(f"{t:07x} <- {va + i - (2 if kind.startswith('jcc') else 1):07x} {kind}")
            for i in np.nonzero(v == np.uint32(0x10000000 + t))[0].tolist():
                print(f"{t:07x} <- {va + i:07x} imm/ptr in code (prev byte {int(d[i-1]):02x})")
        else:
            raw = s.get_data(); p = raw.find(struct.pack('<I', 0x10000000 + t))
            while p >= 0:
                print(f"{t:07x} <- {va + p:07x} data pointer"); p = raw.find(struct.pack('<I', 0x10000000 + t), p + 1)
