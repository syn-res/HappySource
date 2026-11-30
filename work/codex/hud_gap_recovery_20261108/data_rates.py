"""Extract original AP-cost buff records and parameter provenance."""
import hashlib
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr, strict_json

out = HERE/'output'
source = ROOT/'Data/json/item/BuffSeedParam.json'
raw = source.read_bytes()
decoded = decode_bfbr(raw, recover_adler=True)
data = json.loads(strict_json(decoded))
records = []

def visit(value, path=()):
    if isinstance(value, dict):
        if 'UseAp' in value or 'TeamUseAp' in value:
            records.append(dict(path=list(path), use_ap=value.get('UseAp'), team_use_ap=value.get('TeamUseAp')))
        for key, child in value.items():
            visit(child, (*path, key))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            visit(child, (*path, index))

visit(data)
(out/'ap_buff_rates.json').write_text(json.dumps(dict(source=source.relative_to(ROOT).as_posix(),
    source_sha256=hashlib.sha256(raw).hexdigest(), payload_sha256=hashlib.sha256(decoded).hexdigest(),
    records=records), indent=2)+'\n','utf-8')
for record in records:
    print(record)
