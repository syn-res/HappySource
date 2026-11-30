"""Produce the reviewed requests 1-5 handoff; exploratory traces stay separate."""
import hashlib
import json
from pathlib import Path
import re
import sys
import recover
import reference_rules as rules
sys.path.insert(0,str(recover.ROOT))
import bfbr_decode

def load(name):return json.loads((recover.HERE/'output'/name).read_text('utf-8'))
def source_json(path):return json.loads(bfbr_decode.strict_json(path.read_bytes()))
def proxy_table(image,name,registration):
    doc=load(name);ins=sorted({i['rva']:i for t in doc['traces'] for i in t['instructions']}.values(),key=lambda x:x['rva'])
    callback=None;rows=[]
    for i in ins:
        if i['mnemonic']!='push' or not re.fullmatch('0x[0-9a-f]+',i['operands']):continue
        rva=int(i['operands'],16)-image.base
        if image.executable(rva):callback=rva
        elif callback is not None and i['annotation']:
            text=i['annotation']
            if '.proxy_' not in text:
                rows.append(dict(name=text,callback_rva=f'0x{callback:X}',name_store_rva=f"0x{i['rva']:X}"))
                callback=None
    return dict(registration_rva=registration,methods=rows,evidence=name)

def main():
    im=recover.resolver.Image();data=recover.HERE/'output/data'
    patterns=source_json(data/'SkillObtainingPattern.json')['JsonPlayerParam']
    skill_params=source_json(data/'PlayerSkillParam.json')['JsonPlayerParam']['skillParam_']
    by_skill={v['kind_']:v for v in skill_params.values()}
    categories={k:{'A':0,'B':1,'T':2}[v['button_']] for k,v in by_skill.items() if v.get('button_') in ('A','B','T')}
    examples=[]
    for cls in ('warrior','cleric','mage','berserker','engineer','sylph'):
        pattern=patterns[cls+'SkillObtain_']['pat000']
        order=[pattern['skill'+str(i)+'_'] for i in range(1,10)]
        examples.append(dict(class_name=cls,pattern='pat000',ordered_skills=order,
                             levels=[dict(level=l,slots=rules.initial_skills(order,categories,l)) for l in range(1,6)]))
    tutorial=source_json(data/'titles/CT__cam_TUTORIAL_01.json')['JsonCampaignTitle']
    lessons=[]
    for name,record in tutorial['mission_'].items():
        lessons.append(dict(id=name,**{k:record[k] for k in ('TitleTextID','StageBres','StageSettingID','NormalRebirthTime','PenaltyRebirthTime','StartWaitTime','EndWaitTime') if k in record}))
    proxies={}
    for path,evidence,entry in (
        ('Data.Core.proxy_','select_proxy_registration.json','0xD59720'),
        ('State.Protocol.Death.proxy_','select_death_proxy.json','0xD5A020'),
        ('State.Protocol.Selected.proxy_','select_selected_proxy.json','0xD5B800'),
        ('State.Protocol.Core.proxy_','select_core_timing.json','0xD5E310')):
        proxies[path]=proxy_table(im,evidence,entry)
    assert [x['name'] for x in proxies['Data.Core.proxy_']['methods']]==['getTowerNum','getCharaNum','requestChara','requestTower','requestCastle','nearBuilding']
    assert [x['name'] for x in proxies['State.Protocol.Selected.proxy_']['methods']]==['onCreate','entry','exit','getStatus','setName','createModels','renderModel']
    movie_evidence=load('movie_contract_evidence.json');result=movie_evidence[0]
    placements={x['name']:x for x in result['root_placements']}
    assert [(placements[n]['frame'],placements[n]['character']) for n in ('result1','result1_2','result2')]==[(50,473),(51,612),(52,641)]
    assert {f['name'] for f in result['functions']} >= {'setResultInfoTotal','changeTab','changeScreenForResult','refreshScreenResult1','r0init','r1init','r2init'}
    report=dict(format='happywars-native-ui-requests-1-5/1',version='PC 1.70',image_sha256=im.sha256,
        address_convention='RVAs; image base 0x10000000',scope='Recovery handoff and portable reference rules; Claude owns runtime integration.',
        skills=dict(
            pattern_assignment='63D470 -> A57BA0, stores per class at controller+334+4*class',
            weights='single-precision normalized cumulative rate_; first cumulative >= random; caller supplies random',
            campaign_filter='campaign argument true excludes campaign_=false; false includes both',
            learning='63D1C0: first unowned skill in pattern order with fewer than 3 skills in its button category; disabled by 685630 -> effect+0xD4',
            initial_learning='692604..6926A7: extra attempts from effect+0xC8, then one, then one per current level; equipment grants precede this loop; all-skills override is separate',
            level_up='693C00: increase-only; one learn attempt when controller+330 is true, even if the argument jumps multiple levels; 63D340 normally increments levels sequentially to max 5',
            slot_storage=dict(A=dict(array='actor+5D8',count='actor+5E4'),B=dict(array='actor+5EC',count='actor+5F8'),T=dict(array='actor+600',count='actor+60C')),
            readiness='63B4B0 / 63B570 / 63B630: duration==0 ->1; otherwise 1 - remaining[skill]/duration. Remaining controller+64+4*skill; configured skill+54.',
            cooldown_tick='63C334..63C3BB fragment: all 64 floats max(0,remaining-context.dt); parent alive/paused/action guards separate',
            affordability='63B170: AP at actor+4C >= effective cost from 693950. Effective cost is not always literal costAP_.',
            hud_writer='BF38C0: first matching skill id at cell+C; writes cell+3CD4; cell=panel+3CF8+row*B718+column*3D08',
            params=[dict(name=k,**v) for k,v in skill_params.items()],examples=examples,
            level_fields_caution='881140 serializes skill1Level_..skill9Level_ for a different Ex object. Those names do not establish ordinary in-match unlock thresholds.',
            open=['native dictionary traversal order versus JSON order','all equipment/mode/script grant and disable overrides','selected-slot and full casting-state adapter','all cooldown-start and effect multiplier paths']),
        hud=dict(
            kill_log=dict(formatter='716780',tokens={'B':0,'W':1},colors=dict(no_viewer='ffffff',self='f0f020',same_team='2dc6ff',other_team='ff5c5c'),
                          markup="<font color='#%s'>%s</font>",viewer_team='resolved player+3C',viewer_name='resolved player+4C UTF16; self comparison uses token-length prefix',
                          filter='BD4500: nonzero event/filter mask intersection; then allow-all or a matching nonnegative id across two arrays of 4 ids',
                          lines='BD38D0 -> BD4130, descriptor limit -5, budget 0x1000; UTF16 output capacity 0xFFF',
                          open=['complete event-id/localized-template producer','expiry/scroll policy','malformed and untrusted text handling']),
            minimap=dict(zoom='BD80CF..BD811C: scales[map+5AC] / scales[map+5B0]; scales pointer map+5A0',
                         descriptor='BD6FF0: descriptor+10 copies scale vector; +1C/+20 indexes; +24 radius; native defaults are not asserted here',
                         radius='BD85F5..BD868E: radius=(map+59C)*(map+5EC)/zoom; square thresholds r^2,4*r^2,16*r^2',
                         map_scale='BD804F..BD80CF: initial world-rect width / movie-rect width -> map+5EC; inverse ->5F0',
                         orientation='BD7F50 writes byte+5E8 and dirty byte+614. BD8696..BD88C6 translates by negative center; flag=1 omits the extra heading rotation, flag=0 adds angle -(headingDegrees+0)*pi/180 before stage affine.',
                         camera_heading='BD81BA..BD8355 obtains view slot camera record and uses negative X/Z direction; C0B1C0 ->degrees',
                         open=['actual descriptor scale values/default index per screen','effective zoom input to index update','fully verified stage world-to-map adapter and icon/team/fog policies'])),
        result=dict(movie='Data/scaleform/UI_menu2.bres: result.sgfx',pages=[dict(mode=i,label='a'+str(i),frame=50+i,clip=n,character=c) for i,(n,c) in enumerate((('result1',473),('result1_2',612),('result2',641)))],
                    tab_paths=['_root.bg.bgplate.ranking_select.ranking_select'+str(i) for i in (1,2,3)],
                    owner='movie character 267 frame24: changeScreenForResult selects tab by root screenMode. Root changeTab forwards to bg.changeTab.',
                    input_caution='For menuMode0 bg.changeTab reads Key.getCode(); supplying its pushCode argument alone does not establish a page change.',
                    data_methods=['setResultInfoTotal','setResultInfoWarrior','setResultInfoCleric','setResultInfoMage'],
                    data_arguments=['lScore','kScore','sScore','tScore','kCnt','dCnt','aRanking','kRanking','sRanking','tRanking','cRanking','dRanking','aScore','level','culExp','nexExp'],
                    data_types=[3]*16,native_wrapper='D3D050; checked at original movie virtual+5C boundary',
                    rank_methods=['setRank(old,new)','setRankBar(previousPoints,currentPoints)'],
                    rank_disabled='D3BBBF: setRankBar(-1,-1); movie hides rank widgets for sentinel',
                    open=['live native controller lifecycle/rank/quest sources for every mode','runtime timeline/focus/AS2 parity and character preview integration']),
        tutorial=dict(movie='Data/scaleform/UI_menu.bres: campaign.sgfx',other_movie='UI_campaign/campaign.sgfx uses a different API',
                      row_method='setMissionSelectParam',arguments=['i','cn','ch','cs','cm','fn','fc'],types=[3,4,4,4,4,3,3],
                      omitted_eighth_argument='sf (MissionIsSelect); do not silently claim native supplies it',
                      native_wrapper='C24F10..C25038; seven conversions checked; final invoke continuation 24A7300 has no raw bytes',
                      locked_title='$TXMCT00015',help_keys=['$TXCMT00011','$TXCMT00012','$TXCMT00013'],
                      lock_behavior='C246AC -> 2B5D18E: failed mission condition replaces title/help/summary/mission and help-array entry with locked token; index0 bypasses that check',
                      refresh='refleshTutorialSelectScreen -> tutorial.updateTutorialName(); tutorial.refreshScreen()',
                      focus='setFocusTutorialButton(i) accepts 1..6 only when MenuName=tutorial_mission; native selectedIndex+1',
                      native_help_call='updateTutorialHelpInfo referenced at 2AA523D but no such function found in the extracted movie; do not invent its implementation',
                      lessons=lessons,open=['meaning/source of each mission-condition helper result','complete startup menu title/layout and fifth/sixth row policy','live lesson-launch and progression integration']),
        select=dict(movie='Data/scaleform/UI_Select.bres: Select.sgfx',legacy='UI_hud/Select.sgfx has an incompatible old root API; exact legacy API names have no native image references in this recovery',
                    proxies=proxies,scope='Resolve existing AS2 Data/State namespace objects; native D58DC0 uses movie GetVariable virtual+44, then methods are set on that object. These are not _root.* callback names.',
                    states=['State.ToFirstSortie','State.ToRespown','State.ToSelectMonument','State.ToViewList','State.ReToRespown','State.ReToViewList'],
                    state_construction='D43430: movie virtual+34 constructs state class with one Boolean(true) argument. D42FB0 chooses ToFirstSortie; D431D0 ToRespown.',
                    lifecycle='native core.active at29A3A3E; core.process calls286BF3C/2AD5664. Full scheduling/order remains open.',
                    selected_fields=['disables_ (3 arrays of3 Boolean values)','job_ (Number)','sets_ (3 Number values)','imageUrl_ (String img://job%d)'],
                    death_fields=['murderer_ (String)','telop_ (Wide String, native type5)','imageUrl_ (String img://heropopup%d)'],
                    numeric_getters=[dict(method='gameTime',rva='D5E730',offset='protocol+8+61C',type=3),dict(method='respownTime',rva='D5E800',offset='protocol+8+620',type=3),dict(method='getStatus',rva='D5C490',offset='protocol+8+62C',type=3)],
                    open=['full native tower/player snapshot producer and state-to-game synchronization','dynamic thumbnail/image providers','meaning of all status values and permission/set-disables mapping','runtime AS2 state-machine/input fidelity']),
        user_requirement='Bindings remain editable in this version: effective persisted bindings must drive gameplay, Controls, help and glyphs together.')
    (recover.HERE/'output/contract.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
    print('Contract: 5 requested areas;',sum(len(x['methods']) for x in proxies.values()),'Select proxy methods;',len(lessons),'tutorial lessons;',len(skill_params),'skill records')

if __name__=='__main__':main()
