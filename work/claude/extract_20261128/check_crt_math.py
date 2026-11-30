"""Identify the two CRT float routines used by the target-cursor ranking B9AA70 by executing their original bytes.

Both are called as `movss xmm0, x; call F; <use xmm0>` (MSVC SSE2 float helpers: argument and result in xmm0).
Runs the original protector-scattered code in Unicorn (no stubs; any execution outside the image fails), feeds known
inputs and compares with Python's math. Control: 0x1094638 must behave as acos.
Output: output/check_crt_math.json."""
import json, math, struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'extract_20261110'))
import nx
from unicorn import x86_const as ux

HERE = Path(__file__).resolve().parent
m, image = nx.machine()


def call(entry, x):
    m.uc.reg_write(ux.UC_X86_REG_XMM0, struct.unpack('<I', struct.pack('<f', x))[0])
    m.run(entry, allowed=[(0, 0x4000000)])
    raw = m.uc.reg_read(ux.UC_X86_REG_XMM0) & 0xffffffff
    return struct.unpack('<f', struct.pack('<I', raw))[0]


rows = []
names = {'sin': math.sin, 'cos': math.cos, 'tan': math.tan, 'acos': math.acos, 'asin': math.asin, 'atan': math.atan}
for entry in (0x1094638, 0x10944E9):
    samples = []
    for x in (0.0, 0.25, 0.5, 0.75, 0.9):
        samples.append((x, call(entry, x)))
    matches = [n for n, f in names.items() if all(abs(f(x) - y) < 1e-5 for x, y in samples)]
    rows.append(dict(entry=f'{entry:08X}', samples=samples, matches=matches, instructions_last=m.count))
    print(f'{entry:08X}', samples, '->', matches)
assert rows[0]['matches'] == ['acos'], rows[0]
assert len(rows[1]['matches']) == 1, rows[1]
out = HERE / 'output' / 'check_crt_math.json'
out.write_text(json.dumps({'image_sha256': image.sha256, 'cases': rows}, indent=1) + '\n', 'utf-8')
print('->', out)
