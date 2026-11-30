"""Sort and deduplicate traced instructions; a view is not a behavior proof."""
import argparse
import json
import re
from pathlib import Path

p = argparse.ArgumentParser()
p.add_argument('files', nargs='+')
p.add_argument('--range', default='0:0xffffffff')
p.add_argument('--match', default='.')
p.add_argument('--limit', type=int, default=160)
a = p.parse_args()
lo, hi = (int(x, 0) for x in a.range.split(':'))
for name in a.files:
    doc = json.loads(Path(name).read_text('utf-8'))
    ins = {i['rva']: i for t in doc['traces'] for i in t['instructions']}
    print('FILE', name)
    n = 0
    for rva, i in sorted(ins.items()):
        line = f"{rva:08x} {i['mnemonic']:8} {i['operands']} ; {i.get('annotation', '')}"
        if lo <= rva < hi and re.search(a.match, line):
            print(line)
            n += 1
            if n >= a.limit:
                print('VIEW LIMIT')
                break
