"""Print a hw_recover trace in address order, compact. usage: v.py label [start end]"""
import json, sys
from pathlib import Path
H = Path(__file__).parent
r = json.load(open(H / 'output' / (sys.argv[1] + '.json')))
lo = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0
hi = int(sys.argv[3], 16) if len(sys.argv) > 3 else 1 << 32
seen = {}
for t in r['traces']:
    for i in t['instructions']:
        seen[i['rva']] = i
keys = list(seen[next(iter(seen))].keys()) if seen else []
for a in sorted(seen):
    if lo <= a < hi:
        i = seen[a]
        extra = ' ; ' + str(i['string']) if i.get('string') else ''
        print(f"{a:07x} {i.get('mnemonic','')} {i.get('op_str', i.get('operands',''))}{extra}")
