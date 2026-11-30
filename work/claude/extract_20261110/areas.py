"""Tabulate StageSetTable area_ entries named after towers / castles (respawn areas) across all stages."""
import sys, glob, collections, os, json
sys.path.insert(0, '.')
from bfbr_decode import decode_bfbr, strict_json
c = collections.Counter(); ex = {}; rows = []
for f in sorted(glob.glob('Data/json/stage/*_stage_set_table.json')):
    d = json.loads(strict_json(decode_bfbr(open(f, 'rb').read(), recover_adler=True)))
    for k, v in d['JsonStageSetTable'].get('area_', {}).items():
        if k.startswith(('gfmo', 'gcmo')) and not k.endswith('_siege'):
            key = (k[:4], v.get('type'), v.get('option'), v.get('attach'), round(abs(v['right'] - v['left'])),
                   round(abs(v['bottom'] - v['top'])), v.get('rotation'))
            c[key] += 1; ex.setdefault(key, os.path.basename(f) + ':' + k)
            rows.append(dict(stage=os.path.basename(f), tag=k, **v))
for k, n in c.most_common(): print(n, k, ex[k])
open('work/claude/extract_20261110/output/respawn_areas.json', 'w').write(json.dumps(rows, indent=0))
print(len(rows), 'areas')
