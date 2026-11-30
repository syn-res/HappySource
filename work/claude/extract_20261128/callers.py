"""Direct callers / references of an RVA in the canonical image: E8/E9 rel32 sites in both code sections and absolute
VA dwords anywhere (vtables, pushes). Static candidates only; a byte match inside data is not proof of a call.

  python -B callers.py 0x6AF990
"""
import struct, sys
import img


def find(target):
    im = img.image()
    hits = []
    for s in im.code:
        raw = im.data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
        base = s.VirtualAddress
        for op in (0xE8, 0xE9):
            start = 0
            b = bytes([op])
            while True:
                i = raw.find(b, start)
                if i < 0 or i + 5 > len(raw):
                    break
                rel = struct.unpack_from('<i', raw, i + 1)[0]
                if (base + i + 5 + rel) & 0xffffffff == target:
                    hits.append(('call' if op == 0xE8 else 'jmp', base + i))
                start = i + 1
    for r in img.xref(target + im.base):
        hits.append(('abs', r))
    return hits


if __name__ == '__main__':
    t = int(sys.argv[1], 0)
    for kind, at in find(t):
        print(f'{kind:4} {at:08X}')
