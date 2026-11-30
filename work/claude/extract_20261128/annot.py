"""Linear disassembly with string / float annotations: python -B annot.py RVA COUNT"""
import struct, sys
import img
def show(a, n):
    im = img.image()
    for at, m, o in img.dis(a, n):
        note = ''
        for tok in o.replace(',', ' ').replace('[', ' ').replace(']', ' ').split():
            if tok.startswith('0x1') and len(tok) == 10:
                v = int(tok, 16) - 0x10000000
                try:
                    s = img.cstring(v, 60)
                    if s and len(s) > 2 and all(32 <= ord(ch) < 127 for ch in s):
                        note += f'   ; "{s}"'
                    elif 0x1387000 <= v < 0x15ef000 and '[' in o:
                        note += f'   ; f32 {struct.unpack("<f", im.read(v, 4))[0]:g}'
                except Exception:
                    pass
        print(f'{at:08X}  {m} {o}{note}')
if __name__ == '__main__':
    show(int(sys.argv[1], 0), int(sys.argv[2], 0) if len(sys.argv) > 2 else 40)
