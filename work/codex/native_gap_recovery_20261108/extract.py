"""Join native enum registrations and native icon table, retaining exact RVAs."""
import hashlib
import json
from pathlib import Path
import re
import struct
import sys
import recover

HERE, ROOT = recover.HERE, recover.ROOT
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr, strict_json

def main():
    image = recover.resolver.Image()
    doc = json.loads((HERE / 'output/skill_enum.json').read_text('utf-8'))
    ins = sorted({i['rva']: i for t in doc['traces'] for i in t['instructions']}.values(), key=lambda x:x['rva'])
    enums = []
    for n, i in enumerate(ins):
        if i['mnemonic'] != 'call' or i['operands'] != '0x10a5d3d0':
            continue
        pushes = [x for x in ins[max(0,n-5):n] if x['mnemonic']=='push']
        if len(pushes) < 2:
            continue
        value, name = pushes[-2:]
        try:
            label = recover.cstring(image, int(name['operands'],0)-image.base)
            number = int(value['operands'],0)
        except (ValueError, UnicodeDecodeError):
            continue
        if label.startswith('SKILL_'):
            enums.append(dict(name=label, value=number, registration_rva=i['rva'], name_push_rva=name['rva']))
    by_id = {r['value']:r for r in enums}
    icons = []
    for index in range(128):
        rva = 0x13e4c78 + 12*index
        frame, kind_id, roulette_id = struct.unpack('<III', image.read(rva,12))
        if kind_id == 0:
            sentinel = dict(rva=rva, values=[frame,kind_id,roulette_id])
            break
        icons.append(dict(rva=rva, frame=frame, kind_id=kind_id, kind=by_id.get(kind_id,{}).get('name'),
                          third_column=roulette_id))
    else:
        raise AssertionError('missing native sentinel')
    assert len({x['kind_id'] for x in icons}) == len(icons)
    payload = decode_bfbr((ROOT / 'Data/json/player/PlayerSkillParam.json').read_bytes(), recover_adler=True)
    params = json.loads(strict_json(payload))['JsonPlayerParam']['skillParam_']
    names = {p.get('kind_'):name for name,p in params.items()}
    runtime = dict((n,int(f)) for n,f in re.findall(r'\{"([^"]+)",\s*(\d+)\}', (ROOT/'src/runtime/hud.cpp').read_text('utf-8')))
    corrections = []
    comparisons = []
    for row in icons:
        row['data_name'] = names.get(row['kind'])
        if row['data_name'] in runtime:
            comparisons.append(dict(name=row['data_name'], runtime_frame=runtime[row['data_name']],native_frame=row['frame']))
        if row['data_name'] in runtime and runtime[row['data_name']] != row['frame']:
            corrections.append(dict(name=row['data_name'], current_frame=runtime[row['data_name']], native_frame=row['frame'], rva=row['rva']))
    assert all(r['kind'] for r in icons), 'an icon ID lacks a recovered native enum registration'
    result = dict(image_sha256=image.sha256, enums=enums, icons=icons, sentinel=sentinel,
                  fallback_frame=1, native_lookup_range=[0xc02c65,0xc02ccf], runtime_corrections=corrections,
                  runtime_comparisons=comparisons,runtime_source_sha256=hashlib.sha256((ROOT/'src/runtime/hud.cpp').read_bytes()).hexdigest(),
                  note='Frame column is proved by its native consumer. Third column retained without assigning unproved semantics.')
    (HERE/'output/skill_icons.json').write_text(json.dumps(result,indent=2)+'\n','utf-8')
    print('Native enums',len(enums),'icon entries',len(icons),'sentinel',hex(sentinel['rva']))
    print('Corrections:',corrections)

if __name__ == '__main__':
    main()
