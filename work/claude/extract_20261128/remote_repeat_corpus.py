"""Corpus inventory: every shipped action containing command::RemoteRepeat, with its position, terminator commands,
clip loop flags and the other game commands it contains. Input: Codex's faithful UTF-8 JSON views (read only).
Output: output/remote_repeat_actions.json (+ summary on stdout). Duplicate keys are preserved (pair lists)."""
import glob, hashlib, json, os, re
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
VIEWS = ROOT / 'work/codex/data_recovery_20261128/JSON-UTF8/json/action'


def load(path):
    text = path.read_text('utf-8-sig')
    text = re.sub(r'(?m)^\s*//[^\n]*', '', text)
    return json.loads(text, object_pairs_hook=lambda kv: kv)


def short(c):
    return (c or '').split('::')[-1]


def main():
    rows, files = [], {}
    for path in sorted(VIEWS.glob('*.json')):
        files[path.name] = hashlib.sha256(path.read_bytes()).hexdigest()
        for name, cmds in load(path):
            if not isinstance(cmds, list):
                continue
            items = [dict(c) for c in cmds if isinstance(c, list)]
            classes = [c.get('@class') for c in items]
            if 'command::RemoteRepeat' not in classes:
                continue
            anm = [c for c in items if short(c.get('@class')) == 'Anm']
            rows.append(dict(file=path.name, action=name, position=classes.index('command::RemoteRepeat'),
                             terminators=sorted({short(c) for c in classes if short(c) in ('FrameEnd', 'Endless', 'Cancel', 'TotalFrame')}),
                             anm=[{k: v for k, v in a.items() if k != '@class'} for a in anm],
                             commands=[short(c) for c in classes]))
    out = HERE / 'output' / 'remote_repeat_actions.json'
    out.write_text(json.dumps({'input_view_sha256': files, 'count': len(rows), 'actions': rows}, indent=1, ensure_ascii=False) + '\n', 'utf-8')
    for r in rows:
        print(f"{r['file']:24} {r['action']:34} pos {r['position']} end {','.join(r['terminators']) or '-':10} anm {[ {k: a.get(k) for k in a if 'loop' in k.lower() or k in ('name_','anmName_')} for a in r['anm']]}")
    print(len(rows), 'actions ->', out)


if __name__ == '__main__':
    main()
