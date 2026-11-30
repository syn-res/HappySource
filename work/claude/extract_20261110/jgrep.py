"""Search every BFBR JSON under Data/ (and JSON members of BRES files) for regexes. usage: jgrep.py REGEX... (project root)"""
import sys, re
from pathlib import Path
sys.dont_write_bytecode = True
ROOT = Path.cwd(); sys.path[:0] = [str(ROOT), str(ROOT / 'work/claude'), str(ROOT / 'tools')]
from bfbr_decode import decode_bfbr
import bres, bres_tool
sys.stdout.reconfigure(encoding="utf-8", errors="replace")
pats = [re.compile(a.encode()) for a in sys.argv[1:]]
def scan(label, data):
    for n, line in enumerate(data.splitlines(), 1):
        if any(p.search(line) for p in pats):
            print(f"{label}:{n}: {line.strip().decode('cp932', 'replace')[:200]}")
for p in sorted((ROOT / 'Data').rglob('*')):
    if p.suffix == '.json':
        scan(p.relative_to(ROOT / 'Data').as_posix(), decode_bfbr(p.read_bytes(), recover_adler=True))
    elif p.suffix == '.bres':
        root = bres.parse(bres_tool.load_bres(p))
        for c in root.children[1].children:
            if c.tag == b'FILE':
                name = bres.ps_value(c.prop('name'))
                if name.endswith(('.json', '.nut')):
                    scan(p.relative_to(ROOT / 'Data').as_posix() + '!' + name, c.find(b'FB  ')[0].data)
