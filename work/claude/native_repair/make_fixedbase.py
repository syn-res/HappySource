"""Make the fixed-base candidate: a copy of the canonical analysis image with IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE
(0x0040) cleared, so Windows maps it at its build base 0x10000000 (where the unpacker produced its pointer values;
see unreloc_scan.py). One header byte changes; the canonical image is only read.
  python -I make_fixedbase.py <canonical.pe> <out.exe>"""
import hashlib, struct, sys
src, dst = sys.argv[1], sys.argv[2]
b = bytearray(open(src, 'rb').read())
want = '67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa'
assert hashlib.sha256(b).hexdigest() == want, 'unexpected canonical hash'
pe = struct.unpack_from('<I', b, 0x3c)[0]; off = pe + 24 + 70
old = struct.unpack_from('<H', b, off)[0]; new = old & ~0x0040
struct.pack_into('<H', b, off, new)
open(dst, 'wb').write(b)
print(f'offset {off:#x}: DllCharacteristics {old:#06x} -> {new:#06x}; ImageBase {struct.unpack_from("<I", b, pe + 24 + 28)[0]:#x}')
print('out sha256', hashlib.sha256(b).hexdigest())
