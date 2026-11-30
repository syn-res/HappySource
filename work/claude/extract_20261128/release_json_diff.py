"""Structural diff of decoded BFBR JSON: reference Data vs the Rally Point release copy.
Inputs: output/release_decoded/{ref,rel}/<path>.json (bfbr_decode.py --strict-json output).
  python -B release_json_diff.py > output/release_json_diff.txt"""
import json
from pathlib import Path
W = Path(__file__).resolve().parent / 'output' / 'release_decoded'
def walk(a, b, path, out):
    if type(a) != type(b):
        out.append(f'{path}: {json.dumps(a)[:100]} -> {json.dumps(b)[:100]}'); return
    if isinstance(a, dict):
        for k in sorted(set(a) | set(b), key=str):
            if k not in a: out.append(f'{path}.{k}: + {json.dumps(b[k], ensure_ascii=False)[:400]}')
            elif k not in b: out.append(f'{path}.{k}: - {json.dumps(a[k], ensure_ascii=False)[:400]}')
            else: walk(a[k], b[k], f'{path}.{k}', out)
    elif isinstance(a, list):
        if len(a) != len(b): out.append(f'{path}: list len {len(a)} -> {len(b)}')
        for i, (x, y) in enumerate(zip(a, b)): walk(x, y, f'{path}[{i}]', out)
        for i in range(len(a), len(b)): out.append(f'{path}[{i}]: + {json.dumps(b[i], ensure_ascii=False)[:400]}')
        for i in range(len(b), len(a)): out.append(f'{path}[{i}]: - {json.dumps(a[i], ensure_ascii=False)[:400]}')
    elif a != b:
        out.append(f'{path}: {json.dumps(a, ensure_ascii=False)} -> {json.dumps(b, ensure_ascii=False)}')
for p in sorted((W / 'rel').rglob('*.json')):
    name = p.relative_to(W / 'rel').as_posix()
    a = json.loads((W / 'ref' / name).read_text('utf-8')); b = json.loads(p.read_text('utf-8'))
    out = []; walk(a, b, '$', out)
    print(f'=== {name}: {len(out)} differences')
    for o in out: print('  ', o)
