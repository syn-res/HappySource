"""Find float loads `movss xmm, [reg + disp32]` (F3 0F 10 /r, mod=10) and SSE compares/multiplies from given
displacements in both code sections, decoded with Capstone at each candidate (byte hits that do not decode to that
instruction are dropped). Usage: python -B dispscan.py 0x200 0x208 0x210 0x218 [--near RANGE]"""
import struct, sys
import img


def scan(disps):
    im = img.image()
    hits = []
    for s in im.code + [next(x for x in im.sections if x.Name.rstrip(b'\0') == b'.reloc')]:
        raw = im.data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
        for d in disps:
            needle = struct.pack('<I', d)
            start = 0
            while True:
                i = raw.find(needle, start)
                if i < 0:
                    break
                start = i + 1
                for back in (4, 5):      # F3 0F 10 modrm disp32 starts 4 bytes before disp32 (5 with a SIB byte)
                    p = i - back
                    if p < 0:
                        continue
                    rva = s.VirtualAddress + p
                    ins = next(im.md.disasm(raw[p:p + 15], im.base + rva, count=1), None)
                    if ins and ins.mnemonic in ('movss', 'comiss', 'mulss', 'subss', 'addss', 'ucomiss', 'divss') \
                            and f'{d:#x}]' in ins.op_str:
                        hits.append((rva, d, ins.mnemonic, ins.op_str))
    return sorted(set(hits))


if __name__ == '__main__':
    disps = [int(a, 0) for a in sys.argv[1:] if not a.startswith('--')]
    hits = scan(disps)
    for rva, d, m, o in hits:
        print(f'{rva:08X} +{d:#x}  {m} {o}')
    print(len(hits), 'hits')
