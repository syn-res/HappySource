"""Run selected original x86 instructions with explicit service fixtures."""
import importlib.util
import json
import struct

import recover

spec = importlib.util.spec_from_file_location(
    '_hud_test_fixture', recover.ROOT/'work/codex/hud_recovery/native_checks.py')
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
from unicorn import x86_const as ux

OUT = recover.HERE/'output'
CASES = (
    ('enum_ram', 'GIMMICK_BATTERING_RAM', 31),
    ('enum_kill', 'MESSAGE_PLAYER_KILL_BY_GIMMICK', 224),
    ('enum_launch', 'MESSAGE_PLAYER_ACTION_LAUNCH', 201),
    ('enchant_ref2', 'ENCHANT_WIND', 4),
    ('enum_fire', 'SCR_FIRE_BALL', 12),
    ('enum_wall', 'SCR_WALL', 38),
    ('enum_camera', 'SCR_KEY_HELP_CAMERA_02', 2),
)

def f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]

def ranges(name):
    traces = json.loads((OUT/(name+'.json')).read_text('utf-8'))['traces']
    return [(ins['rva'], ins['rva']+len(bytes.fromhex(ins['bytes'])))
            for trace in traces for ins in trace['instructions']]

def main():
    image = recover.resolver.Image()
    machine = fixture.Machine(image)
    registrations = []
    checks = []
    binder = 0xecd880

    for trace_name, name, value in CASES:
        trace = json.loads((OUT/(trace_name+'.json')).read_text('utf-8'))['traces'][0]
        entries = trace['instructions']
        allowed = [(i['rva'], i['rva']+len(bytes.fromhex(i['bytes']))) for i in entries]
        entry = entries[0]['rva']
        machine.run(entry, allowed=allowed, stops=[binder])
        sp = machine.uc.reg_read(ux.UC_X86_REG_ESP)
        continuation, actual_value, name_pointer = (machine.u32(sp + i * 4) for i in range(3))
        assert actual_value == value, (name, actual_value, value)
        assert image.executable(continuation-image.base)
        assert recover.cstring(image, name_pointer-image.base) == name
        registrations.append(dict(name=name, value=value, registration_rva=entry,
                                  string_rva=name_pointer-image.base, binder_rva=binder,
                                  continuation_rva=continuation-image.base))
        checks.append(dict(test='original Squirrel constant binder arguments', name=name, passed=True))

    # Only the original modifier fold runs here. Upstream effect records are fixtures.
    for initial, group4, group8 in (((1.,1.),(.8,1.),(1.,.7)),
                                    ((.9,.75),(.8,.6),(.7,.5)),
                                    ((1.,1.),(1.,1.),(1.,1.))):
        machine.clear()
        machine.put(machine.frame+8, machine.record)
        for offs, base, a, b in zip(((0xcc,0xe4,0x254),(0xd0,0xe0,0x250)),initial,group4,group8):
            field, local4, local8 = offs
            machine.f32(machine.record+field, base)
            machine.f32(machine.frame-local4, a)
            machine.f32(machine.frame-local8, b)
        machine.run(0x62c947, fragment=True, allowed=[(0x62c947,0x62c993)], stops=[0x62c993])
        result = [machine.f(machine.record+field) for field in (0xcc,0xd0)]
        want = [f32(f32(f32(a)*f32(b))*f32(base)) for base,a,b in zip(initial,group4,group8)]
        assert result == want, (result, want)
        checks.append(dict(test='original normal/team effect group fold', passed=True, result=result))

    # Original map builder and append routine. GFx reference assignment and float-vector
    # allocation are fixtures. The last append has a narrowly identified raw .reloc bridge.
    machine.clear()
    machine.common()
    machine.put(machine.frame+8, machine.context)
    machine.f32(machine.context+0x10, 42.)
    vector = machine.frame-0x7c
    vector_data = machine.record+0x2000

    def resize_float_vector(m):
        assert m.ecx() == vector and m.arg(0) == vector
        m.put(vector, vector_data)
        m.put(vector+4, m.arg(1))
        m.ret(pop=8)

    machine.stubs.update({0xbaab30: lambda m: m.ret(m.ecx(),4), 0xbe3160: resize_float_vector})
    machine.run(0xbdab1e, fragment=True, stops=[0xbdabec], allowed=
                ranges('map_build_chain')+ranges('map_zoom_fifth')+[(0x24b2269,0x24b2275)])
    zoom_values = [machine.f(vector_data+i*4) for i in range(machine.u32(vector+4))]
    assert zoom_values == [1,2,4,8,16]
    assert machine.f(machine.frame-0x68) == 42.
    machine.put(machine.frame-0x70, 0xffffffff)
    machine.put(machine.frame-0x6c, 0xffffffff)
    machine.run(0x2f7bfe0, fragment=True, allowed=[(0x2f7bfe0,0x2f7bfee)], stops=[0x2f7bfee])
    assert machine.u32(machine.frame-0x70) == machine.u32(machine.frame-0x6c) == 0
    checks.append(dict(test='original minimap descriptor table and initial indices', passed=True,
                       values=zoom_values, initial_index=0, reference_index=0,
                       analysis_raw_bridge=[0x24b2269,0x24b2275]))

    # Execute the original scale caching and zoom ratio in the production updater.
    for selected, reference in ((0,0),(1,0),(4,0),(3,2),(0,4)):
        machine.clear()
        machine.put(machine.frame-0x2d0,machine.record)
        machine.put(machine.frame+8,machine.context)
        machine.f32(machine.context+0x1c,-512.)
        machine.f32(machine.context+0x24,512.)
        machine.f32(machine.record+0x58c,-64.)
        machine.f32(machine.record+0x594,64.)
        machine.put(machine.record+0x5a0,vector_data)
        for i,value in enumerate(zoom_values): machine.f32(vector_data+i*4,value)
        machine.put(machine.record+0x5ac,selected)
        machine.put(machine.record+0x5b0,reference)
        machine.run(0xbd8040, fragment=True, allowed=[(0xbd8040,0xbd811c)], stops=[0xbd811c])
        assert machine.f(machine.record+0x5ec) == 8.
        assert machine.f(machine.record+0x5f0) == .125
        ratio = machine.f(machine.frame-0x20)
        assert ratio == zoom_values[selected] / zoom_values[reference]
        checks.append(dict(test='original minimap scale and zoom ratio', passed=True, ratio=ratio,
                           selected_index=selected, reference_index=reference))

    for job in (-1,0,1,2,3):
        result = machine.run(0x72b6b0,ecx=machine.record,args=[job,0],allowed=[(0x72b6b0,0x72b741)])
        want = machine.record+0x6ac+job*0x11d8 if 0 <= job < 3 else 0
        assert result == want
        checks.append(dict(test='original fixed-profile job slot', passed=True, job=job))

    for choose in (False,True):
        machine.clear()
        machine.common()
        actor = machine.owner
        learned = []
        def learn(m):
            assert m.ecx() == actor
            learned.append(m.arg(0))
            m.put(actor+0x5d4+8,m.arg(0))
            m.ret(pop=4)
        machine.stubs.update({0x4eb800:lambda m:m.ret(actor),0x694ea0:learn,0x6ee590:lambda m:m.ret()})
        machine.run(0x4f1840,args=[12,int(choose)],allowed=[(0x4f1840,0x4f18b6),
                    (0x695300,0x695355),(0x6d1d10,0x6d1d56)])
        assert learned == [12] and machine.u32(actor+0x5d4) == int(choose)
        checks.append(dict(test='original learn flag triggers skill selection', passed=True, choose=choose))

    for index, active, suppressed, want in ((0,0.,0.,1),(1,2.,0.,2),(2,-1.,0.,3),
                                            (3,2.,0.,4),(4,2.,0.,5),(3,2.,1.,1)):
        machine.clear()
        machine.f32(machine.record+0x16c+index*0x10,active)
        machine.f32(machine.record+0x174+index*0x10,suppressed)
        result = machine.run(0x3fbb10,ecx=machine.record,allowed=[(0x3fbb10,0x3fbd43)])
        assert result == want,(index,result,want)
        checks.append(dict(test='original enchant type query', passed=True, slot=index, result=result))

    for bot_found, state_found, expected in ((False,False,0),(True,False,0),(True,True,1)):
        machine.clear()
        machine.common()
        machine.stubs.update({0x2f1fe0:lambda m:m.ret(m.context),
                              0x4f9370:lambda m:m.ret(m.owner if bot_found else 0,4),
                              0x2b79a0:lambda m:m.ret(m.record if state_found else 0)})
        result=machine.run(0x4f3230,args=[101],allowed=[(0x4f3230,0x4f32ba),(0x3fbb10,0x3fbd43)])
        assert result==expected
        checks.append(dict(test='original script bot enchant missing and inactive returns',passed=True,
                           bot_found=bot_found,state_found=state_found,result=result))

    for flag in (0,1):
        machine.clear()
        machine.common()
        actor=machine.owner
        machine.put(machine.frame-0x94,actor)
        machine.put(machine.frame-0x18,14)
        machine.put(actor+0x5b8,machine.record)
        machine.put(actor+0x5c0,machine.context)
        machine.byte(machine.context+0x24,flag)
        machine.f32(actor+0x468,1.)
        machine.f32(actor+0x46c,1.)
        machine.stubs.update({0x63b2d0:lambda m:m.event('start_recast',4,skill=m.arg(0)),
                              0x2d9cd0:lambda m:m.ret(m.context),
                              0x4e9f50:lambda m:m.event('post_message',4,message=m.arg(0))})
        machine.run(0x6b062c,fragment=True,stops=[0x6b06bc],allowed=
                    [(0x6b062c,0x6b06bc),(0x693730,0x693747)])
        assert machine.f(actor+0x468)==machine.f(actor+0x46c)==0.
        assert [event['name'] for event in machine.events] == ['start_recast']+(['post_message'] if flag else [])
        if flag: assert machine.events[-1]['message']==202
        checks.append(dict(test='original strong-shot post gate and ordering',passed=True,actor_flag=flag))

    for skill,expected in ((31,230),(20,231),(21,231),(22,231),(23,231),(19,None),(24,None),(12,None)):
        machine.common()
        machine.stubs[0x4e9f50]=lambda m:m.event('post_message',4,message=m.arg(0))
        machine.run(0x4ea1d0,args=[0,skill],ecx=machine.record,allowed=[(0x4ea1d0,0x4ea21e)])
        assert [event['message'] for event in machine.events]==([] if expected is None else [expected])
        checks.append(dict(test='original begin-cast notification selector',passed=True,skill=skill,message=expected))

    for duration,suppressed,expected in ((0.,0.,'fire_ball_shot_weak'),
                                         (1.,0.,'fire_ball_shot'),
                                         (-1.,0.,'fire_ball_shot'),
                                         (1.,1.,'fire_ball_shot_weak')):
        machine.clear()
        machine.common()
        machine.put(machine.frame-0x88,machine.owner)
        machine.put(machine.frame+8,machine.output)
        machine.put(machine.owner+0x5b8,machine.record)
        machine.f32(machine.record+0x17c,duration)
        machine.f32(machine.record+0x184,suppressed)

        def record_action(m):
            m.event('action',4,action=recover.cstring(image,m.arg(0)-image.base))

        machine.stubs.update({0x5f50:lambda m:m.ret(),0x36e560:record_action,0x2dbc00:record_action})
        machine.run(0x6afc75,fragment=True,allowed=[(0x6afc75,0x6afd6a)],stops=[0x6afd6a])
        assert machine.events[0]['action']==expected and machine.u32(machine.output+0x2c)==12
        checks.append(dict(test='original fire-ball action branch',passed=True,action=expected,skill=12))

    for code in (4,5):
        for first,second,base in ((0,0,6),(1,0,0x5f),(0,1,0x6d),(1,1,0x5f)):
            machine.clear()
            machine.put(machine.frame-0xf4,machine.record)
            machine.put(machine.frame+0x10,code)
            machine.byte(image.base+0x1cd30ab,first)
            machine.byte(image.base+0x1cd30ac,second)
            machine.run(0xbbb7b6,fragment=True,allowed=[(0xbbb7b6,0xbbb81c)],stops=[0xbbb81c])
            expected=base+int(code==5)
            assert machine.u32(machine.record+0x10788)==expected
            checks.append(dict(test='original HUD start descriptor dispatch',passed=True,
                               input=code,first_flag=first,second_flag=second,descriptor=expected))

    # Real selector and predicate. List nodes and insertion into the result list
    # are fixtures. Timestamp ordering is deliberately independent of insertion order.
    for categories, max_chars, expected in (([8]*7,4096,[6,5,4,3,2]),
            ([8,8,8,8,1,8,1],4096,[5,3,2,1,0]), ([8]*7,30,[6,5])):
        machine.clear()
        machine.common()
        source = machine.record+0x100
        selector = machine.record+0x200
        list_end = source+8
        history = machine.record+0x1000
        nodes = machine.record+0x2000
        received = []
        machine.byte(selector,8)
        machine.put(selector+0x18,-5)
        machine.put(selector+0x1c,max_chars)
        for i, category in enumerate(categories):
            record = history+i*0x40
            node = nodes+i*0x10
            machine.put(node,record)
            machine.put(node+8,node-0x10 if i else list_end)
            machine.byte(record+0x1c,category)
            machine.byte(record+0x1d,1)
            machine.put(record+0x38,10)
            machine.put(record+0x3c,[10,500000,50,2000,230,7,0][i])
        machine.put(source+0x10,nodes+(len(categories)-1)*0x10)

        def append_result(m):
            received.append((m.arg(1)-0x10-history)//0x40)
            m.ret(pop=8)

        machine.stubs[0xf0a690]=append_result
        machine.run(0xbd4130,ecx=source,args=[machine.output,selector],allowed=[(0xbd4130,0xbd45c7)])
        assert received==expected,(received,expected)
        checks.append(dict(test='original recent-log selection and strict text budget',passed=True,
                           selected=received,character_budget=max_chars))

    # Seed modifier merge uses the two multiplicative AP fields in the aggregate.
    seeds=json.loads((OUT/'ap_buff_rates.json').read_text('utf-8'))['records']
    by_name={record['path'][-1]:record for record in seeds}
    for seed_names in (['Buff_UseApDown_02','Buff_TeamUseApDown_00'],
                       ['Buff_spc_Supporter','Buff_spc_SkillBoost'],
                       ['Buff_UseApDown_00','Buff_UseApUP_02']):
        machine.clear()
        machine.put(machine.frame-0x10,machine.record)
        machine.put(machine.frame+8,machine.context)
        for offset in (0x148,0x14c): machine.f32(machine.record+offset,1.)
        expected_rates=[1.,1.]
        for name in seed_names:
            row=by_name[name]
            for i,(offset,key) in enumerate(((0x148,'use_ap'),(0x14c,'team_use_ap'))):
                value=f32(row[key] if row[key] is not None else 1.)
                machine.f32(machine.context+offset,value)
                expected_rates[i]=f32(expected_rates[i]*value)
            machine.run(0x829a65,fragment=True,allowed=[(0x829a65,0x829aa7)],stops=[0x829aa7])
        result=[machine.f(machine.record+offset) for offset in (0x148,0x14c)]
        assert result==expected_rates
        checks.append(dict(test='original multiplicative AP buff fold with shipped rates',passed=True,
                           seeds=seed_names,rates=result))

    # Choose deltas that distinguish the two slopes below level ten and exercise
    # every breakpoint. Each expected delta follows directly from its anchor levels.
    level_cases=[(level,[100,205,255,405,605],delta) for level,delta in
                 ((1,0),(2,10),(7,60),(8,75),(9,90),(10,105),(11,115),
                  (15,155),(16,165),(30,305),(31,315),(50,505))]
    level_cases.extend([(31,[100,100,100,100,110],1),
                        (31,[100,100,100,100,90],-1),
                        (50,[100,205,-1,-1,-1],105),
                        (50,[100,205,255,-1,-1],155),
                        (7,[205,100,100,100,100],-60)])
    for level,anchors,expected in level_cases:
        raw_result=machine.run(0xa39070,args=[level,*anchors],allowed=[(0xa39070,0xa393e7)])
        result=raw_result if raw_result < 0x80000000 else raw_result-0x100000000
        assert result==expected,(level,anchors,result,expected)
        checks.append(dict(test='original equipped-item level delta',passed=True,level=level,
                           anchors=anchors,delta=result))

    # First of the six original item stat rolls. Other seed ranges are empty.
    for seed,level,delta in ((0,1,0),(0x12345678,8,75),(98765,15,155)):
        machine.clear()
        rng=machine.frame-0x14
        machine.run(0xf076f0,args=[seed],ecx=rng,allowed=ranges('item_seed_rng_init'))
        machine.put(machine.frame-4,machine.record)
        machine.put(machine.frame-0x18,machine.owner)
        machine.put(machine.frame+8,machine.output)
        machine.put(machine.owner+0x2c,level)
        for i,anchor in enumerate((100,120,205,255,405,605)):
            machine.put(machine.record+0x1dc+i*4,anchor)
        machine.run(0xa3cc79,fragment=True,allowed=ranges('item_seed_roll')+ranges('item_seed_int')+
                    [(0xa39070,0xa393e7)],stops=[0xa3cee5])
        t=(seed ^ (seed << 11)) & 0xffffffff
        w=0x05491333
        r=w ^ (w >> 19) ^ t ^ (t >> 8)
        expected=100+(r & 0x7fff)%20+delta
        assert machine.u32(machine.output)==expected
        checks.append(dict(test='original seeded attack roll plus level delta',passed=True,
                           seed=seed,level=level,attack=expected))

    payload = dict(image_sha256=image.sha256, image_base=image.base,
                   registrations=registrations, checks=checks)
    (OUT/'focused_native_checks.json').write_text(json.dumps(payload,indent=2)+'\n','utf-8')
    print(f'{len(checks)}/{len(checks)} native checks passed')

if __name__ == '__main__':
    main()
