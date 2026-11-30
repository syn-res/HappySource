"""Find original JSON records relevant to native icon lookups; no inputs modified."""
import hashlib
import json
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr

pattern = re.compile(rb'Warrior[0-9][0-9]|[Ss]kill[Ii]con|[Ii]con[Ff]rame')
rows = []
for path in sorted((ROOT / 'Data/json').rglob('*.json')):
    raw = path.read_bytes()
    payload = decode_bfbr(raw, recover_adler=True)
    hits = list(pattern.finditer(payload))
    if not hits:
        continue
    encoding = 'utf-8-sig'
    try:
        text = payload.decode(encoding)
    except UnicodeDecodeError:
        encoding = 'cp932'
        text = payload.decode(encoding)
    safe = path.stem
    out = HERE / 'output/data' / (safe + '.source.json')
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(payload)
    row = dict(path=path.relative_to(ROOT).as_posix(), source_sha256=hashlib.sha256(raw).hexdigest(),
               payload_sha256=hashlib.sha256(payload).hexdigest(), encoding=encoding, hits=len(hits),
               export=out.relative_to(ROOT).as_posix())
    rows.append(row)
    print(row['path'], len(hits), [text[max(0, text.find(m.group().decode('ascii'))-40):text.find(m.group().decode('ascii'))+100] for m in hits[:3]])
(HERE / 'output/data_probe.json').write_text(json.dumps(rows, indent=2) + '\n', 'utf-8')
