"""Reproduce reviewed requests 1-5 evidence and verify preserved originals."""
import argparse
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
 'skill_learn_index':0x63d1c0,'skill_append':0x694ea0,'skill_contains':0x695150,
 'skill_pattern_choose':0x692460,'skill_levelup':0x693c00,'exp_level_poll':0x63d340,
 'skill_pattern_assign':0x63d470,'skill_weighted_picker':0xa57ba0,
 'skills_root_fields':0x881790,'skill_levels_reg':0x881140,'skill_pattern_reg':0x880d30,
 'skill_initial_extra':0x6855d0,'skill_disabled':0x685630,
 'skill_ratio_a':0x63b4b0,'skill_ratio_b':0x63b570,'skill_ratio_team':0x63b630,
 'skill_usable':0x63b170,'skill_cost_param':0x693950,'skill_update':0x632190,
 'skill_cooldown_update3':0x63bb90,'skill_packet_update':0xbf38c0,
 'kill_text_resolve':0x716780,'kill_line_update':0xbd38d0,'kill_write':0xbd4500,
 'map_init':0xbd6ff0,'map_update':0xbd7f80,'map_rotation_setter':0xbd7f50,
 'minimap_actor_projection':0xbebe00,'minimap_angle':0xc0b1c0,
 'result_total_data':0xd3d050,'result_total_owner':0xd39060,'result_init_all':0xd3bc00,
 'tutorial_mission7':0xc24f10,'tutorial_refresh':0x286d5d0,'tutorial_focus':0x2888e57,
 'tutorial_help_labels':0x2845263,'tutorial_list_help':0xc246ac,'tutorial_list_submit':0xc24705,
 'select_proxy_base':0xd58dc0,'select_proxy_registration':0xd59720,
 'select_death_proxy':0xd5a020,'select_selected_proxy':0xd5b800,'select_core_timing':0xd5e310,
 'select_selected_oncreate':0xd5b9d0,'select_death_oncreate_full':0xd5a160,
 'selected_status':0xd5c490,'select_time_getter_a':0xd5e730,'select_core_respown_time':0xd5e800,
 'core_respawn_timer':0xd5e8d0,'select_first_state':0xd42fb0,'respawn_state_native':0xd431d0,
 'select_process':0xd43430,'select_activate_call':0x29a3a3e,
 'select_process_invoke_a':0x286bf3c,'select_process_invoke_b':0x2ad5664,
}

def sha(path):
    with path.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()

def main():
    p=argparse.ArgumentParser(__doc__);p.add_argument('--refresh-evidence',action='store_true');args=p.parse_args()
    OUT.mkdir(exist_ok=True);commands=[];steps=[]
    if args.refresh_evidence:
        command=['work/codex/ui_followup/recover.py','--limit','10000']
        for name,rva in TRACES.items():command+=['--trace',f'{name}={rva:#x}']
        for name,lo,hi in (('result_data16',0xd3d0b6,0xd3e000),('tutorial_call7',0xc24f76,0xc25300),('tutorial_populate',0xc24630,0xc24850)):
            command+=['--chain',f'{name}={lo:#x}:{hi:#x}']
        command+=['--linear','kill_formatter_full=0x716780:0x400','--linear','kill_filter_tail=0xbd4584:0x43','--linear','result_rank_native=0xd3bb20:0x300']
        commands+=[command,['work/codex/ui_followup/catalog.py','--movies','^(UI_menu2/result|UI_menu/campaign|UI_campaign/campaign|UI_Select/Select|UI_hud/Select|UI_mission/mission)'],
                   ['work/codex/ui_followup/export_data.py']]
    commands += [[f'work/codex/ui_followup/{name}.py'] for name in ('movie_evidence','extract_contract','native_checks')]
    for number,command in enumerate(commands,1):
        result=subprocess.run([sys.executable,'-B',*command],cwd=ROOT,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,encoding='utf-8')
        log=OUT/f'validation_step_{number}.log';log.write_text(result.stdout,'utf-8')
        steps.append(dict(command=[sys.executable,'-B',*command],exit_code=result.returncode,log=log.relative_to(ROOT).as_posix()))
        print(log.name,'exit',result.returncode)
        if result.returncode:print(result.stdout[-2000:]);return result.returncode
    audit=json.loads((ROOT/'docs/EDITABILITY_AUDIT.json').read_text('utf-8-sig'))
    failures=[]
    for row in audit['data_source_manifest']:
        if sha(ROOT/row['path'])!=row['source_sha256']:failures.append(row['path'])
    for row in audit['binary_reference']:
        if sha(ROOT/row['path'])!=row['sha256']:failures.append(row['path'])
    manifest=json.loads((OUT/'data/manifest.json').read_text('utf-8'))
    for row in manifest:
        if sha(ROOT/row['source'])!=row['source_sha256']:failures.append(row['source'])
        source=Path(row['source']);clear=OUT/'data'/source.name
        if sha(clear)!=row['decoded_sha256']:failures.append(str(clear))
        for member in row['members']:
            path=OUT/'data'/source.stem/member['export']
            if sha(path)!=member['sha256']:failures.append(str(path))
    movies=json.loads((OUT/'movie_inventory.json').read_text('utf-8'))
    checked_movies=[]
    for path in sorted((OUT/'movies').rglob('*.sgfx')):
        relative=path.relative_to(OUT/'movies');archive,name=relative.parts
        row=next(x for x in movies if x['archive']==archive and x['movie']==name)
        if sha(path)!=row['payload_sha256']:failures.append(str(path))
        if sha(ROOT/'Data/scaleform'/f'{archive}.bres')!=row['source_sha256']:failures.append(archive)
        checked_movies.append(relative.as_posix())
    native=json.loads((OUT/'native_execution.json').read_text('utf-8'))
    contract=json.loads((OUT/'contract.json').read_text('utf-8'))
    source_paths=[*HERE.glob('*.py'),HERE/'README.md',ROOT/'docs/NATIVE_UI_REQUESTS_1_5.md',
                  ROOT/'bfbr_decode.py',ROOT/'work/claude/bres.py',ROOT/'work/claude/goal/as2_dis.py',
                  ROOT/'work/codex/hud_recovery/recover.py',ROOT/'work/codex/hud_recovery/movie_graph.py',
                  ROOT/'work/codex/hud_recovery/native_checks.py',ROOT/'work/codex/keyboard_recovery/native_checks.py',
                  ROOT/'work/codex/keyboard_recovery/extract_contract.py',ROOT/'work/codex/stub_resolver/resolver.py',
                  ROOT/'work/codex/ui_controller/ui_xrefs.py',ROOT/'work/codex/ui_controller/followup_analyzer.py',
                  ROOT/'work/codex/unpack/HappyWars.analysis.pe']
    evidence_paths=[OUT/(name+suffix) for name in TRACES for suffix in ('.json','.asm')]
    evidence_paths += [OUT/(name+suffix) for name in ('result_data16','tutorial_call7','tutorial_populate') for suffix in ('.json','.asm')]
    evidence_paths += [OUT/'kill_formatter_full.asm',OUT/'kill_filter_tail.asm',OUT/'result_rank_native.asm',
                       OUT/'contract.json',OUT/'movie_contract_evidence.json',OUT/'native_execution.json',OUT/'data/manifest.json',OUT/'movie_inventory.json']
    evidence_paths += list((OUT/'movies').rglob('*.*'))
    report=dict(format='happywars-native-ui-followup-validation/1',checked_at_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                passed=not failures and native['failed']==0,steps=steps,native_cases=native['passed'],
                original_data_files_checked=len(audit['data_source_manifest']),reference_binaries_checked=len(audit['binary_reference']),
                original_hash_failures=failures,original_movies_checked=checked_movies,
                sources={p.relative_to(ROOT).as_posix():sha(p) for p in source_paths},
                evidence={p.relative_to(ROOT).as_posix():sha(p) for p in evidence_paths},
                unresolved={name:contract[name]['open'] for name in ('skills','result','tutorial','select')},
                hud_unresolved={name:contract['hud'][name]['open'] for name in ('kill_log','minimap')},
                boundary='Read-only native/movie/data recovery, portable rules and explicit bounded x86 fixtures. No original client/DLL launch, runtime edits/build/suite, manual UI or visual-parity claim.')
    (OUT/'validation.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
    print(f"Native {native['passed']}/{native['passed']} PASS; original baseline {len(audit['data_source_manifest'])} Data + {len(audit['binary_reference'])} binaries; movies {len(checked_movies)}; PASS={report['passed']}")
    return 0 if report['passed'] else 1

if __name__=='__main__':raise SystemExit(main())
