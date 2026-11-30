"""Read only: find `push imm32` of given values in the canonical analysis image and print RVA, section and the
bytes around each hit (for the LauncherDll RString labels the game shows in its error dialogs).
  python -B find_push.py <image> <value> [<value> ...]"""
import re, struct, sys

b = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', b, 0x3c)[0]
nsec = struct.unpack_from('<H', b, pe + 6)[0]
opt = struct.unpack_from('<H', b, pe + 20)[0]
secs = []
for i in range(nsec):
    o = pe + 24 + opt + 40 * i
    name = b[o:o + 8].rstrip(b'\0').decode('latin1')
    vsz, va, rsz, raw = struct.unpack_from('<IIII', b, o + 8)
    secs.append((name, va, raw, rsz))


def rva(off):
    for name, va, raw, rsz in secs:
        if raw <= off < raw + rsz:
            return off - raw + va, name
    return None, None


for v in sys.argv[2:]:
    val = int(v, 0)
    for m in re.finditer(re.escape(b'\x68' + struct.pack('<I', val)), b):
        r, s = rva(m.start())
        if r is not None:
            print(f'{val} push at rva {r:#x} ({s}) bytes: {b[m.start() - 24:m.start() + 16].hex()}')
