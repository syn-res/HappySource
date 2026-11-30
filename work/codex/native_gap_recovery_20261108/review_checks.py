"""Run existing focused tests for Claude's new Select/HUD integration; no source edits."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import sys
import time

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
os.environ['HWRT_EXE']=str(ROOT/'build/claude-dev/Release/hwrt.exe')
spec=importlib.util.spec_from_file_location('_current_runtime_review',ROOT/'src/tests/run_runtime_tests.py')
suite=importlib.util.module_from_spec(spec);spec.loader.exec_module(suite)
names=['test_select_screen_on_live_death_and_respawn','test_hud_skill_panel_matches_clone',
       'test_hud_learning_roulette','test_hud_message_log_events']
paths=[ROOT/'build/claude-dev/Release/hwrt.exe',ROOT/'src/tests/run_runtime_tests.py']
hashes={p.relative_to(ROOT).as_posix():hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
cases=[]
for name in names:
    started=time.perf_counter()
    try:
        getattr(suite,name)()
        row=dict(name=name,passed=True)
    except Exception as e:
        row=dict(name=name,passed=False,error=repr(e))
    row['seconds']=round(time.perf_counter()-started,3);cases.append(row)
    print('PASS' if row['passed'] else 'FAIL',name,row.get('error',''),flush=True)
changed=[p.relative_to(ROOT).as_posix() for p in paths if hashlib.sha256(p.read_bytes()).hexdigest()!=hashes[p.relative_to(ROOT).as_posix()]]
report=dict(cases=cases,hashes=hashes,changed_during_run=changed,passed=all(r['passed'] for r in cases) and not changed,
            scope='Existing headless regression checks, including saved-clone images; no new manual or full-game parity claim.')
(HERE/'review/integration_checks.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
raise SystemExit(0 if report['passed'] else 1)
