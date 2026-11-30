"""Reproduce reviewed HUD evidence/checks; verify original Data and binaries."""
import datetime
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
OUT=HERE/'output'

TRACES={
    'hpmp_update':0xbd2b70,'hud_snapshot_update':0xbeaea0,'hpmp_commit':0xbd30d0,
    'gauge_value':0xbd0310,'gauge_max':0xbd0410,'gauge_update':0xbcfea0,
    'gauge_flash':0xbd0590,'gauge_scale_tail':0xbd0160,
    'exp_value':0xbd0b70,'exp_scale':0xbd0c80,'exp_level_assign':0xbd0c60,
    'exp_threshold':0x688420,'exp_table':0x686300,'scale_wrapper':0xc0ada0,
    'level_value':0xbd1060,'level_update':0xbd0f80,
    'timer_update3':0xc08a00,'timer_set':0xc08990,'timer_digits':0xc09400,
    'timer_normal':0xc09000,'timer_warn':0xc08df0,'timer_red':0xc08b90,'timer_infinite':0xc09210,
    'skills_update':0xc05250,'skill_slot_constructor':0xc00dc0,'skill_descriptor':0xc01e50,
    'skill_cell_set':0xc02120,'skill_cooldown_real':0xc016d0,'skill_value_tick':0xc032c0,'skill_tick':0xc03bb0,
    'map_constructor':0xbd6ff0,'map_update':0xbd7f80,'map_tick':0xbdb770,
    'minimap_castle_transform':0xbde140,'minimap_army_transform':0xbdf2c0,'minimap_player_transform':0xbe0970,
    'minimap_affine':0xf392e0,'minimap_project_real':0xbd4850,
    'message_bind_entry':0xbd3810,'log_update':0xbd38d0,'log_append':0xbd3db0,
    'log_commit_text':0xbd3e03,'log_text_tick':0xbd3f90,'log_add_line':0xbd4000,
    'display_commit':0xc09b60,'goto_frame_sdk':0xf2df40,'frame_range_helper':0xc0ae70,
    'frame_advance_helper':0xc0a410,'text_html':0xe0aa20,
}
CHAINS={'hpmp_binding_chain':(0xbd2a1d,0xbd2b70),'exp_binding_chain':(0xbd07e0,0xbd0b10),
        'timer_binding_chain':(0xc08710,0xc088d0),'skill_binding_chain':(0xc04b74,0xc05250)}

def sha(path):
    with path.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()

def main():
    OUT.mkdir(exist_ok=True)
    steps=[]
    native_args=['work/codex/hud_recovery/recover.py','--catalog']
    for name,rva in TRACES.items():native_args+=['--trace',f'{name}={rva:#x}']
    for name,(lo,hi) in CHAINS.items():native_args+=['--chain',f'{name}={lo:#x}:{hi:#x}']
    native_args+=['--linear','hud_hp_max_source=0xbeb37f:0x172']
    commands=[native_args,['work/codex/hud_recovery/movies.py'],['work/codex/hud_recovery/movie_graph.py'],
              ['work/codex/hud_recovery/extract_contract.py'],['work/codex/hud_recovery/native_checks.py']]
    for number,args in enumerate(commands,1):
        cmd=[sys.executable,'-B',*args]
        result=subprocess.run(cmd,cwd=ROOT,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,encoding='utf-8')
        log=OUT/f'check_{number}.log';log.write_text(result.stdout,'utf-8')
        steps.append(dict(command=cmd,exit_code=result.returncode,log=log.relative_to(ROOT).as_posix()))
        print(log.name,'exit',result.returncode)
        if result.returncode:print(result.stdout[-2500:])
    audit=json.loads((ROOT/'docs/EDITABILITY_AUDIT.json').read_text('utf-8-sig'))
    failures=[]
    for row in audit['data_source_manifest']:
        if sha(ROOT/row['path'])!=row['source_sha256']:failures.append(row['path'])
    for row in audit['binary_reference']:
        if sha(ROOT/row['path'])!=row['sha256']:failures.append(row['path'])
    native=json.loads((OUT/'native_checks.json').read_text('utf-8'))
    contract=json.loads((OUT/'contract.json').read_text('utf-8'))
    evidence_paths=[OUT/(name+suffix) for name in (*TRACES,*CHAINS) for suffix in ('.json','.asm')]
    evidence_paths += [OUT/'hud_hp_max_source.asm',OUT/'hud_catalog.json']
    source_paths=[*HERE.glob('*.py'),ROOT/'docs/HUD_NATIVE_CONTRACT.md',HERE/'README.md',
                  ROOT/'bfbr_decode.py',ROOT/'work/claude/bres.py',ROOT/'work/claude/goal/as2_dis.py',
                  ROOT/'work/codex/keyboard_recovery/native_checks.py',ROOT/'work/codex/keyboard_recovery/extract_contract.py',
                  ROOT/'work/codex/stub_resolver/resolver.py',ROOT/'work/codex/ui_controller/ui_xrefs.py',
                  ROOT/'work/codex/ui_controller/followup_analyzer.py',ROOT/'work/codex/unpack/HappyWars.analysis.pe']
    evidence_paths += [*OUT.glob('movies/*.json'),*OUT.glob('movies/*.txt'),OUT/'contract.json',OUT/'native_checks.json']
    report=dict(format='happywars-hud-validation/1',checked_at_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                passed=not failures and all(x['exit_code']==0 for x in steps),steps=steps,
                native_cases=native['passed'],movie_paths=len(contract['bindings']),binary_anchors=len(contract['binary_anchors']),
                original_data_files_checked=len(audit['data_source_manifest']),reference_binaries_checked=len(audit['binary_reference']),
                original_hash_failures=failures,sources={p.relative_to(ROOT).as_posix():sha(p) for p in source_paths},
                reviewed_evidence={p.relative_to(ROOT).as_posix():sha(p) for p in evidence_paths},
                scope='Read-only native/movie recovery and bounded original-x86 fixtures. No runtime modifications, client execution, runtime-suite or visual parity claim.',
                remaining=[x['id'] for x in contract['unresolved']])
    (OUT/'validation.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
    print(f"Native {native['passed']} PASS; {len(contract['bindings'])} movie paths; originals {len(audit['data_source_manifest'])}+{len(audit['binary_reference'])}; PASS={report['passed']}")
    return 0 if report['passed'] else 1

if __name__=='__main__':raise SystemExit(main())
