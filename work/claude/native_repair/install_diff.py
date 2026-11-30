"""Read only: compare the launcher install folder with (a) the release file list from the VM REPAIR diff and (b) the
launcher's own integrity manifest (%APPDATA%/HappyWarsLauncher/integrity-*.json), to name files the launcher would
report missing.  python -B install_diff.py <install folder>"""
import csv, glob, json, os, sys

inst = sys.argv[1]
here = os.path.dirname(os.path.abspath(__file__))
proj = os.path.abspath(os.path.join(here, '..', '..', '..'))


def tree(r):
    s = set()
    for dp, _, fn in os.walk(r):
        for f in fn:
            s.add(os.path.relpath(os.path.join(dp, f), r).replace(os.sep, '/'))
    return s


have = tree(inst)
ref = {'Data/' + p for p in tree(os.path.join(proj, 'Data'))}
added = set()
with open(os.path.join(proj, 'work/claude/extract_20261128/output/release_data_diff.tsv'), encoding='utf-8') as f:
    for row in csv.reader(f, delimiter='\t'):
        if row and row[0] == 'ADDED':
            added.add('Data/' + row[1])
rel = ref | added
miss = sorted(p for p in rel if p not in have)
print(f'install files {len(have)}; release Data {len(rel)}; missing vs release Data: {len(miss)}')
for p in miss[:60]:
    print('  missing', p)

for m in glob.glob(os.path.join(os.environ['APPDATA'], 'HappyWarsLauncher', 'integrity*.json')):
    j = json.load(open(m, encoding='utf-8'))
    def walk(o, out):
        if isinstance(o, dict):
            for k, v in o.items():
                if isinstance(v, (dict, list)):
                    walk(v, out)
                elif k.lower() in ('path', 'file', 'name', 'relativepath') and isinstance(v, str):
                    out.add(v.replace('\\', '/'))
            if all(isinstance(k, str) and ('/' in k or '\\' in k or '.' in k) for k in list(o)[:5]) and o:
                out.update(k.replace('\\', '/') for k in o)
        elif isinstance(o, list):
            for v in o:
                walk(v, out)
    names = set(); walk(j, names)
    names = {n for n in names if '.' in n.split('/')[-1]}
    lower = {h.lower() for h in have}
    mm = sorted(n for n in names if n.lower() not in lower and n.lower().lstrip('/') not in lower)
    print(f'{os.path.basename(m)}: top keys {list(j)[:6] if isinstance(j, dict) else type(j).__name__}; listed files {len(names)}; not in install {len(mm)}')
    for n in mm[:40]:
        print('  manifest-missing', n)
