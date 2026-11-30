"""Assemble the reviewed PC1.70 HUD contract and verify its binary/movie anchors.

Semantic annotations are the result of manual native/movie analysis, not claims
of automatic decompilation. Unknowns are part of the contract.
"""
import hashlib
import json
import re
import struct
import recover

def extract():
    image=recover.resolver.Image()
    out=recover.HERE/'output'
    movies=json.loads((out/'movies/original_manifest.json').read_text('utf-8'))
    graph=json.loads((out/'movies/UI_NewHUD_HUD.sgfx.graph.json').read_text('utf-8'))
    known_paths={row['path'] for row in graph['paths']}
    def anchor(rva,hexbytes):
        expected=bytes.fromhex(hexbytes)
        assert image.read(rva,len(expected))==expected,hex(rva)
        return dict(rva=f'0x{rva:X}',bytes=hexbytes)
    anchors=[anchor(0xbd2c92,'f30f104020'),anchor(0xbd2cbe,'f30f104224'),
             anchor(0xbd2cea,'f30f10412c'),anchor(0xbd2d16,'8b4828'),
             anchor(0xbeb548,'f30f114020'),anchor(0xbeb574,'f30f114024'),
             anchor(0xc0943c,'b93c000000'),anchor(0xc09452,'b90a000000'),
             anchor(0xf2df6f,'48'),anchor(0xc01c56,'83c818')]
    f32=lambda rva:struct.unpack('<f',image.read(rva,4))[0]
    constants=dict(gauge_cap=f32(0x13e3d78),trail_delay=f32(0x13a1c2c),
                   trail_step_per_update=f32(0x13e3d74),geometry_coefficient=f32(0x13e3e74),
                   geometry_divisor=f32(0x13e3e70),warning_seconds=f32(0x1691588),
                   final_seconds=f32(0x169158c),animation_fps=f32(0x139f804))
    assert constants==dict(gauge_cap=250,trail_delay=.5,trail_step_per_update=.25,
                          geometry_coefficient=8.5,geometry_divisor=f32(0x13e3e70),
                          warning_seconds=60,final_seconds=10,animation_fps=60)
    functions=[]
    for node in graph['timelines']:
        for script in node['scripts']:
            for signature in script['functions']:
                m=re.match(r'function ([^(]+)\((.*?)\)',signature)
                if m:
                    functions.append(dict(name=m[1],parameters=[] if not m[2] else m[2].split(', '),
                                          timeline_character=node['character'],frame=script['frame']))
    bindings=[]
    def bind(name,path,kind,evidence,**extra):
        assert path in known_paths,path
        bindings.append(dict(name=name,path=path,kind=kind,evidence=evidence,**extra))
    hp='_root.HUD.HPMPSet'
    for field,clip,offset in (('hp','HPGauge',0x518),('ap','MPGauge',0x1e78)):
        bind(field,hp+'.'+clip,'display_xscale',['BD2B70','BD0310','hpmp_binding_chain'],
             snapshot_offset='0x20' if field=='hp' else '0x24',native_widget_offset=hex(offset),
             rule='min(raw_current,250); no lower clamp in the recovered setter')
    for name,clip in (('hp_trail','HPDamage'),('hp_background','HPGageB'),('ap_background','MPGageB'),
                      ('hp_flash','flash_HP'),('ap_flash','flash_AP'),('exp','LVGauge'),('exp_max','LVgauge_max'),
                      ('level','Lv'),('status','Status')):
        bind(name,hp+'.'+clip,'native_child',['hpmp_binding_chain','movie_graph'])
    bind('level_text',hp+'.Lv.Lv_core.LVtext','text',['BD1060','movie_graph'],format='{0}',value_type='integer rendered as decimal text')
    bind('message_log','_root.HUD.MessageLogSet','frame_and_text',['BD3810','BD38D0','BD3DB0'],
         frames=dict(default=1,campaign=2),text_child='Text',native_text_binding_status='inferred from movie and consumer; init tail lacks raw bytes')
    for panel in ('SkillSet','SkillSet_mouse'):
        bind(panel,'_root.HUD.'+panel,'skill_panel',['skill_binding_chain','F08C3E','movie_graph'])
        for row in range(1,4):
            for col in range(1,4):
                bind(f'{panel}_{row}_{col}',f'_root.HUD.{panel}.skill{row}_{col}','skill_cell',
                     ['2ED52C5','C05250','movie_graph'],row=row,column=col)
    bind('minimap','_root.HUD.MapSet','native_minimap',['BD6FF0','BD7F80','BDB770'])
    for suffix in ('map_map','map_map.map_dummy','map_iconset','map_iconset.mapI_directionSet','map_monuset','me'):
        bind('minimap_'+suffix,'_root.HUD.MapSet.'+suffix,'native_child',['BD6FF0','movie_graph'])
    timer='_root.HUD.MapSet.map_TimeSet'
    bind('timer',timer,'timer_root',['C08710','timer_binding_chain'])
    timer_names={0x520:'mugen',0xa28:'time_left',0xf30:'time_center',0x1438:'time_right',
                 0x1940:'time_red_left',0x1e48:'time_red_center',0x2350:'time_red_right',
                 0x2858:'time_flash_left',0x2d60:'time_flash_left.Text',
                 0x3268:'time_flash_right',0x3770:'time_flash_right.Text'}
    for off,suffix in timer_names.items():
        bind('timer_'+suffix,timer+'.'+suffix,'text' if 'Text' in suffix or off in (0xa28,0xf30,0x1438,0x1940,0x1e48,0x2350) else 'clip',
             ['timer_binding_chain','C08A00','movie_graph'],native_widget_offset=hex(off),
             native_binding_complete=off!=0x3770)
    contract=dict(format='happywars-pc170-hud-contract/1',image_sha256=image.sha256,image_base=hex(image.base),
        address_convention='RVA hexadecimal, add image_base for VA',original_movies=movies,binary_anchors=anchors,
        constants=constants,bindings=bindings,movie_functions=functions,
        architecture=dict(primary='Data/scaleform/UI_NewHUD.bres:HUD.sgfx',legacy='Data/scaleform/UI_hud.bres:HUD.sgfx',
                          communication='cached nested GFx display objects; display-info/text/frame operations, plus root AS2 methods',
                          root_hp_setters_present=False,frame_convention='native wrapper frame is one-based; GFx F2DF40 decrements before timeline call; EXP range includes 0 explicitly'),
        hpmp=dict(update_rva='0xBD2B70',snapshot_update_rva='0xBEAEA0',snapshot_pointer='*(player_context+8)',
                  fields={'0x18':'HP/maxHP ratio','0x1C':'AP/maxAP ratio','0x20':'raw HP','0x24':'raw AP','0x28':'level u32',
                          '0x2C':'EXP fraction','0x30':'EXP u32','0x34':'previous EXP','0x38':'EXP delta u32',
                          '0x3C':'class/type identifier copied from gameplay record+3C; not assigned a class-name enum here',
                          '0xD0':'gameplay record pointer','0xD4':'max HP','0xD8':'max AP','0xE5':'hide predicate flag','0xE6':'second hide flag'},
                  gameplay_sources=dict(hp='+0x48 f32',ap='+0x4C f32',exp='+0x50 u32',level='+0x34 u32',max_hp='6942E0(gameplay)',max_ap='694710(gameplay)'),
                  visible='snapshot exists AND !snapshot.E5 AND !snapshot.E6 AND controller.enabled(+8)!=0 AND !controller.suppressed(+C)',
                  update_order=['HP current','AP current','EXP fraction','level text','changed max HP/AP','max-increase flashes if same class/type','sync EXP level','HP trail tick','AP trail tick','level effect tick','status icons'],
                  geometry=dict(fill='min(current,250)',background='(8.5*min(maximum,250)-40)/8.1f',flash='(8.5*min(maximum,250)+50)/9'),
                  damage_trail='cap both widths at displayed maximum; on increase snap trail and reset delay; on decrease wait until delay>=0.5 then subtract 0.25 per update; native can undershoot until next update',
                  max_flash=dict(frames=[1,60],fps=60),level_up=dict(skip_level=1,frames=[1,40],fps=60),
                  exp=dict(threshold_helper='688420 -> 686300 -> level record +3C',formula='level1: E/T2 (zero if T2=0); level2..4: min(1,(E-T[level])/(T[level+1]-T[level])) (zero denominator ->0); level>=5:1',
                           widget_range=[0,60],widget_range_fps=60,frame_formula='trunc(60*progress) via C0ADA0; SDK frame0 handling requires integration validation',max_gauge_visible_level=5)),
        timer=dict(update_rva='0xC08A00',source='singleton 2B8FD0 +0x5B4 signed seconds, copied by C08990',
                   thresholds=dict(infinite='seconds<0',normal='seconds==0 or seconds>=60',warning='10<=seconds<60',final='0<seconds<10'),
                   native_states={'1':'normal','2':'warning','3':'final','4':'infinite'},
                   digits=dict(minutes='min(trunc(seconds/60),99)',seconds_tens='trunc((seconds%60)/10)',seconds_ones='seconds%10'),
                   final_animation=dict(frames=[1,10],fps=60,repeat=True),bindings={hex(k):v for k,v in timer_names.items()}),
        skills=dict(controller_rva='0xC05250',cell_stride='0x3D08',row_stride='0xB718',cell_base='+0x3CF8',
                    duplicate_views=['SkillSet','SkillSet_mouse'],bind_array_order='skill1_1,skill1_2,skill1_3,skill2_1,...skill3_3',
                    cell_state_rva='0xC02120',states={'0':'steady','1':'learning roulette; icon list and countdown','2':'post-learning flash'},
                    steady_update_rva='0xC016D0',fill_field='+0x3CD4 f32, writer/meaning not fully recovered',
                    mask_rule='xscale100; yscale100 if fill<=0 or fill>=1 else fill*100; applies to both views',
                    masks=['skill_icon_mask','skill_icon_mask2'],class_icon_formats=['Warrior%d%d','Mage%d%d','Cleric%d%d','Berserker%d%d','Sylph%d%d','Engineer%d%d','Passive%d'],
                    icon_first_index_mapping={'0':2,'1':1,'2':0},
                    callback_names=['PressSkillPanel','RollOverSkillPanel','FocusInSkillPanel','FocusOutSkillPanel'],
                    caution='Learning roulette countdown is not established as gameplay cooldown. Do not invent a cooldown timer from these states.'),
        minimap=dict(controller_init='0xBD6FF0',controller_tick='0xBDB770',map_tick='0xBD7F80',
                     actor_position='HUD player snapshot +C0 pair; other map records +30 pair',
                     affine='x=a*x+b*y+tx; y=c*x+d*y+ty, six f32 at owner+5B4; native primitive F392E0',
                     edge_clamp='BD4850: only if passed distanceSquared>limitSquared; use owner+5CC center and owner+5D8 radius',
                     entity_methods={'13E43A8':'BDE140','13E43C4':'BDF2C0','13E43E0':'BE0970'},
                     callback_registerMiniMapView='BA3320 attaches test_other_symbol_test as diamond; not the production world transform',
                     remaining='stage bounds/zoom/rotation and all object/team/fog filters not fully translated into a portable adapter'),
        message_log=dict(bind='0xBD3810',tick='0xBD38D0',submit='0xBD3DB0',text_buffer='+A22 UTF16 capacity0xFFF',
                         frame_modes={'1':'default','2':'campaign'},filter_bits=24,
                         text_submit='BC9110 -> E0AA20 with GFx value wrapper+518 and generated UTF16 text',
                         remaining='event IDs, localized formatting, scroll/expiry and complete producer traversal not yet recovered'),
        unresolved=[
            dict(id='HUD_ROOT_LIFECYCLE',detail='Exact native scheduling of initialize/show/overlay per match phase; movie function bodies are recovered.'),
            dict(id='HUD_SKILL_FILL_SOURCE',detail='Writer/meaning of +3CD4 and complete game cooldown/AP-affordability feed.'),
            dict(id='HUD_SKILL_LEARNING',detail='All roulette tuning and unlock/selection policy need separate native/data translation.'),
            dict(id='HUD_MINIMAP_ADAPTER',detail='Complete stage-to-map matrix setup and icon filters/team/fog semantics.'),
            dict(id='HUD_LOG_EVENT_FORMATTING',detail='Native event-ID formatting and expiration policy.'),
            dict(id='HUD_EXP_ZERO_FRAME',detail='GFx behavior for explicitly emitted frame0 at zero EXP; do not silently add1.'),
            dict(id='HUD_ADDITIONAL_WIDGETS',detail='Hero popup, banners, voice, team skill prompts, respawn, objective/score and special mode widgets need separate contracts.'),
            dict(id='HUD_RUNTIME_INTEGRATION',detail='Claude owns runtime/UI integration and visual/manual validation; this recovery does not implement it.')],
        external_reference=dict(url='https://help.autodesk.com/cloudhelp/ENU/Scaleform-Help/scaleform_help/game_communication/direct_access.html',
                                use='API terminology only; original-game behavior comes from the hash-gated image and movies'))
    return contract

def main():
    data=extract();dest=recover.HERE/'output/contract.json'
    dest.write_text(json.dumps(data,indent=2)+'\n','utf-8')
    print(f"Contract: {len(data['bindings'])} confirmed movie paths; {len(data['binary_anchors'])} binary anchors; {len(data['unresolved'])} explicit remaining areas")

if __name__=='__main__':main()
