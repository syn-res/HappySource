"""How many saved resolver stops (Codex's and Claude's reports under work/) end at a transfer into `.reloc`.

`invalid_or_external_target_set` is the resolver's stop when a destination is not in an executable section. If many
of those destinations are in `.reloc` (RVA 0x23C5000..0x24CF000), the reloc-as-code driver (trace_reloc.py) can
reopen them. Output: output/reloc_stops.json (per report: stop count, .reloc targets)."""
import collections, glob, json, os
from pathlib import Path

HERE = Path(__file__).resolve().parent
WORK = HERE.parents[1]
LO, HI = 0x23C5000, 0x24CF000


def main():
    per_file, targets, total = {}, collections.Counter(), 0
    for p in WORK.rglob('*.json'):
        s = str(p)
        if any(k in s for k in ('data_recovery', 'BRES', 'labeling', 'JSON-UTF8')) or p.stat().st_size > 60_000_000:
            continue
        try:
            d = json.loads(p.read_text('utf-8'))
        except Exception:
            continue
        found = []

        def walk(o):
            nonlocal total
            if isinstance(o, dict):
                if o.get('reason') == 'invalid_or_external_target_set':
                    total += 1
                    for t in o.get('targets', []):
                        if isinstance(t, int) and LO <= t < HI:
                            found.append(dict(stop=o.get('rva'), target=t))
                for v in o.values():
                    walk(v)
            elif isinstance(o, list):
                for v in o:
                    walk(v)
        walk(d)
        if found:
            per_file[str(p.relative_to(WORK))] = found
            for f in found:
                targets[f['target']] += 1
    out = HERE / 'output' / 'reloc_stops.json'
    out.write_text(json.dumps({'invalid_or_external_stops': total, 'into_reloc': sum(targets.values()),
                               'distinct_reloc_targets': len(targets), 'reports': per_file}, indent=1) + '\n', 'utf-8')
    print('invalid/external stops:', total, ' into .reloc:', sum(targets.values()), ' distinct targets:', len(targets))
    for k, v in sorted(per_file.items(), key=lambda kv: -len(kv[1]))[:20]:
        print(len(v), k)


if __name__ == '__main__':
    main()
