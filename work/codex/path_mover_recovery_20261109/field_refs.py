"""Find candidate field accesses at every byte in a bounded code range."""
import argparse
import re
import struct

from recover import resolver

p = argparse.ArgumentParser(__doc__)
p.add_argument('range')
p.add_argument('fields', nargs='+')
a = p.parse_args()
lo, hi = map(lambda s: int(s, 0), a.range.split(':'))
image = resolver.Image()
data = image.read(lo, hi - lo)
seen = set()
for field in map(lambda s: int(s, 0), a.fields):
    needles = [struct.pack('<I', field)]
    if field < 128:
        needles.append(bytes([field]))
    pattern = b'|'.join(re.escape(needle) for needle in needles)
    for match in re.finditer(pattern, data):
        at = match.start()
        for start in range(max(0, at - 5), at):
            ins = next(image.md.disasm(data[start:start + 15], image.base + lo + start, 1), None)
            if not ins or not re.search(r'\+ ' + hex(field) + r'\]', ins.op_str):
                continue
            rva = ins.address - image.base
            key = (rva + ins.size, ins.op_str)
            if key in seen:
                continue
            seen.add(key)
            print(f'{rva:08x} {ins.mnemonic:8} {ins.op_str}')
