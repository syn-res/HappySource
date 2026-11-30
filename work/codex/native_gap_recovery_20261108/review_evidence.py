"""Record the Tutorial A/B experiment, source isolation and a ready-to-review patch."""
import difflib
import hashlib
import json
from pathlib import Path
import re

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
review=HERE/'review'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
logs={}
for name in ('tutorial_baseline','tutorial_autopilot_guard','tutorial_zoom_cycle'):
    path=review/(name+'.log');text=path.read_text('utf-8',errors='replace')
    logs[name]=dict(log=path.relative_to(ROOT).as_posix(),sha256=digest(path),
                   steps=re.findall(r'^autopilot: step (.*)$',text,re.M),
                   reaches_leave_castle='mission: explain #TXTBA00042' in text,
                   finished='autopilot: not finished' not in text,
                   end=re.findall(r'^autopilot: .*after .*$',text,re.M))
assert not logs['tutorial_baseline']['reaches_leave_castle']
assert not logs['tutorial_autopilot_guard']['reaches_leave_castle']
assert logs['tutorial_zoom_cycle']['reaches_leave_castle']
assert not logs['tutorial_zoom_cycle']['finished'], 'Do not accidentally claim a complete lesson'
shared=ROOT/'src/runtime/main.cpp';copy=review/'source_snapshot/runtime/main.cpp'
before=shared.read_text('utf-8').splitlines(keepends=True)
after=copy.read_text('utf-8').splitlines(keepends=True)
patch=''.join(difflib.unified_diff(before,after,fromfile='a/src/runtime/main.cpp',tofile='b/src/runtime/main.cpp'))
(review/'tutorial_autopilot.patch').write_text(patch,'utf-8')
diffs=[];checked=0
for path in (review/'source_snapshot').rglob('*'):
    if not path.is_file() or path.suffix not in ('.cpp','.h','.inc','.c','.hpp'):continue
    rel=path.relative_to(review/'source_snapshot');current=ROOT/'src'/rel
    if not current.exists() or digest(path)!=digest(current):diffs.append(rel.as_posix())
    checked+=1
assert diffs==['runtime/main.cpp'],diffs
assert sum(line.startswith('-') and not line.startswith('---') for line in patch.splitlines())==1
assert sum(line.startswith('+') and not line.startswith('+++') for line in patch.splitlines())==1
report=dict(experiments=logs,source_files_compared=checked,differing_files=diffs,
            patch='review/tutorial_autopilot.patch',shared_main_sha256=digest(shared),isolated_main_sha256=digest(copy),
            scope='Only test-autopilot input scheduling differs; gameplay/script implementation and original assets unchanged. Proves passage of the zoom step, not completion of the lesson.',passed=True)
(review/'tutorial_comparison.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
print('Tutorial comparison PASS; source differences:',diffs)
