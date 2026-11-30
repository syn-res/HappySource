"""Linear disassembly of the canonical analysis image (read-only research).
Usage: hwdis.py RVA [COUNT] [--back N]   RVA in hex; --back N starts N bytes earlier at the nearest prologue (55 8B EC).
Also: hwdis.py --floats ADDR...  prints the float32 / float64 values at absolute addresses (0x11xxxxxx)."""
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'work/codex/unpack/deps'))
import pefile  # noqa: E402
from capstone import Cs, CS_ARCH_X86, CS_MODE_32  # noqa: E402

IMAGE = ROOT / 'work/codex/unpack/HappyWars.analysis.pe'
BASE = 0x10000000
pe = pefile.PE(str(IMAGE), fast_load=True)
data = IMAGE.read_bytes()


def at(rva, n):
    off = pe.get_offset_from_rva(rva)
    return data[off:off + n]


if sys.argv[1] == '--floats':
    for a in sys.argv[2:]:
        rva = int(a, 16) - BASE
        b = at(rva, 8)
        print(f'{a}: f32 {struct.unpack("<f", b[:4])[0]!r}  f64 {struct.unpack("<d", b)[0]!r}  raw {b.hex()}')
    sys.exit()
rva = int(sys.argv[1], 16)
count = int(sys.argv[2]) if len(sys.argv) > 2 and not sys.argv[2].startswith('--') else 80
if '--back' in sys.argv:
    back = int(sys.argv[sys.argv.index('--back') + 1])
    window = at(rva - back, back)
    p = window.rfind(b'\x55\x8b\xec')
    if p >= 0:
        rva = rva - back + p
md = Cs(CS_ARCH_X86, CS_MODE_32)
code = at(rva, count * 8)
n = 0
for ins in md.disasm(code, BASE + rva):
    print(f'{ins.address - BASE:08x}: {ins.bytes.hex():<20} {ins.mnemonic:<8} {ins.op_str}')
    n += 1
    if n >= count:
        break
