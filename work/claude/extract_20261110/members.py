"""Inventory of every BRES member name under Data/ (read-only) -> output/members.json. Run from the project root."""
import sys, json, hashlib, collections
from pathlib import Path
sys.dont_write_bytecode = True
ROOT = Path.cwd()
sys.path[:0] = [str(ROOT), str(ROOT / 'work/claude'), str(ROOT / 'tools')]
import bres, bres_tool
rows = []
for p in sorted((ROOT / 'Data').rglob('*.bres')):
    try:
        root = bres.parse(bres_tool.load_bres(p))
    except Exception as e:
        rows.append({'bres': p.relative_to(ROOT / 'Data').as_posix(), 'error': str(e)}); continue
    for c in root.children[1].children:
        if c.tag == b'FILE':
            name = bres.ps_value(c.prop('name')); size = bres.pi_value(c.prop('size'))
            rows.append({'bres': p.relative_to(ROOT / 'Data').as_posix(), 'name': name, 'size': size,
                         'sha256': hashlib.sha256(c.find(b'FB  ')[0].data[:size]).hexdigest()})
out = Path(__file__).parent / 'output' / 'members.json'
out.write_text(json.dumps(rows, indent=0), 'utf-8')
ext = collections.Counter(Path(r['name']).suffix.lower() for r in rows if 'name' in r)
print(len(rows), 'members;', dict(ext)); print('errors', sum('error' in r for r in rows))
