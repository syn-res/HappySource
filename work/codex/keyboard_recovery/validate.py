"""Reproduce the contract/native tests and check all original input hashes."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]

def sha(path):
    with path.open('rb') as stream:return hashlib.file_digest(stream,'sha256').hexdigest()

def main():
    steps=[]
    commands=[['work/codex/keyboard_recovery/extract_contract.py'],
              ['-m','unittest','discover','-s','work/codex/keyboard_recovery','-p','test_contract.py','-v'],
              ['work/codex/keyboard_recovery/native_checks.py']]
    for n,args in enumerate(commands):
        command=[sys.executable,'-B',*args]
        result=subprocess.run(command,cwd=ROOT,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        log=HERE/'output'/f'check_{n+1}.log'
        log.write_text(result.stdout,'utf-8')
        steps.append(dict(command=command,exit_code=result.returncode,log=log.relative_to(ROOT).as_posix()))
        print(log.name,'exit',result.returncode)
    audit=json.loads((ROOT/'docs/EDITABILITY_AUDIT.json').read_text('utf-8-sig'))
    failures=[]
    for row in audit['data_source_manifest']:
        if sha(ROOT/row['path'])!=row['source_sha256']:failures.append(row['path'])
    for row in audit['binary_reference']:
        if sha(ROOT/row['path'])!=row['sha256']:failures.append(row['path'])
    native_path=HERE/'output/native_execution.json'
    native=json.loads(native_path.read_text('utf-8'))
    source_paths=[*HERE.glob('*.py'),ROOT/'docs/KEYBOARD_NATIVE_CONTRACT.md',ROOT/'work/codex/stub_resolver/resolver.py',
                  ROOT/'work/codex/ui_controller/ui_xrefs.py',ROOT/'work/codex/ui_controller/followup_analyzer.py',
                  ROOT/'bfbr_decode.py',ROOT/'work/codex/unpack/HappyWars.analysis.pe']
    report=dict(passed=not failures and all(x['exit_code']==0 for x in steps),steps=steps,
                native_case_count=native['case_count'],original_data_files_checked=len(audit['data_source_manifest']),
                reference_binaries_checked=len(audit['binary_reference']),original_hash_failures=failures,
                sources={p.relative_to(ROOT).as_posix():sha(p) for p in source_paths},
                validation_scope='Static native/data evidence and bounded original-x86 execution with explicit service stubs; no runtime changes or live client tests')
    (HERE/'output/validation.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
    print(f"Native {native['case_count']} checks; originals {len(audit['data_source_manifest'])}+{len(audit['binary_reference'])}; PASS={report['passed']}")
    return 0 if report['passed'] else 1

if __name__=='__main__':raise SystemExit(main())
