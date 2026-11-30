"""Reproduce reviewed extraction/checks and verify original hashes; no runtime edits."""
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
def digest(path):
    h=hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda:f.read(4*1024*1024),b''):h.update(block)
    return h.hexdigest()

def main():
    steps=[]
    for name in ('extract.py','script_index.py','native_checks.py','review_evidence.py'):
        command=[sys.executable,'-B',str(HERE/name)]
        result=subprocess.run(command,cwd=ROOT,capture_output=True,text=True)
        log=HERE/'output'/('validate_'+name.replace('.py','.log'))
        log.write_text(result.stdout+result.stderr,'utf-8')
        steps.append(dict(command=command,exit_code=result.returncode,log=log.relative_to(ROOT).as_posix()))
        print(name,'exit',result.returncode,flush=True)
        if result.returncode:raise RuntimeError(result.stderr or result.stdout)
    baseline=json.loads((ROOT/'docs/EDITABILITY_AUDIT.json').read_text('utf-8'))
    source=baseline['data_source_manifest'];binary=baseline['binary_reference']
    originals=[]
    for row in source+binary:
        path=ROOT/row['path'];actual=digest(path)
        expected_hash=row.get('source_sha256',row.get('sha256'))
        expected_size=row.get('source_bytes',row.get('bytes'))
        originals.append(dict(path=row['path'],sha256=actual,unchanged=actual==expected_hash and path.stat().st_size==expected_size))
    current={p.relative_to(ROOT).as_posix() for p in (ROOT/'Data').rglob('*') if p.is_file()}
    expected={r['path'] for r in source}
    native=json.loads((HERE/'output/native_execution.json').read_text('utf-8'))
    icons=json.loads((HERE/'output/skill_icons.json').read_text('utf-8'))
    integration=json.loads((HERE/'review/integration_checks.json').read_text('utf-8'))
    tutorial=json.loads((HERE/'review/tutorial_comparison.json').read_text('utf-8'))
    passed=(all(x['unchanged'] for x in originals) and current==expected and native['failed']==0
            and integration['passed'] and tutorial['passed'] and not icons['runtime_corrections']
            and len(icons['runtime_comparisons'])==49)
    files=list(HERE.glob('*.py'))+[ROOT/'docs/NATIVE_GAPS_2026-11-08.md',HERE/'README.md']
    provenance={p.relative_to(ROOT).as_posix():digest(p) for p in files}
    evidence={p.relative_to(ROOT).as_posix():digest(p) for p in (HERE/'output').rglob('*') if p.is_file() and p.name!='validation.json'}
    report=dict(checked_at_utc=datetime.now(timezone.utc).isoformat(),passed=passed,steps=steps,
                native_cases=native['passed'],integration_cases=len(integration['cases']),
                original_data=len(source),original_binaries=len(binary),originals=originals,
                data_paths_added=sorted(current-expected),data_paths_missing=sorted(expected-current),
                current_runtime_icon_comparisons=len(icons['runtime_comparisons']),source_hashes=provenance,evidence_hashes=evidence,
                scope='Bounded native rules; four existing integration tests and a frozen-source Tutorial A/B experiment. No full lesson, native-client execution, whole-game parity or asset-authoring claim.')
    (HERE/'output/validation.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
    print(f'PASS={passed}; native={native["passed"]}; integration={len(integration["cases"])}; originals={len(source)}+{len(binary)}')
    return 0 if passed else 1

if __name__=='__main__':raise SystemExit(main())
