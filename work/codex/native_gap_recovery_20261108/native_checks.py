"""Bounded execution of newly recovered original x86; no client/OS/DLL runs."""
import importlib.util
import json
from pathlib import Path
import re
import struct
import sys
import recover

spec = importlib.util.spec_from_file_location('_gap_hud_fixture', recover.ROOT/'work/codex/hud_recovery/native_checks.py')
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
Machine = fixture.Machine
from unicorn import x86_const as ux

def f32(v): return struct.unpack('<f',struct.pack('<f',v))[0]

def main():
    im = recover.resolver.Image()
    m = Machine(im)
    cases = []
    contract = json.loads((recover.HERE/'output/skill_icons.json').read_text('utf-8'))
    def case(name,**kw): cases.append(dict(name=name,passed=True,**kw))
    def reset():
        m.uc.mem_write(0x50001000,b'\0'*0x70000)
        m.common()
    def run(entry,args=(),ecx=None,allowed=None,**kw):
        return m.run(entry,args=args,ecx=m.record if ecx is None else ecx,
                     allowed=allowed or [(entry,entry+0x1000)],**kw)
    def wide(ptr):
        raw=bytes(m.uc.mem_read(ptr,256))
        end=next(i for i in range(0,256,2) if raw[i:i+2]==b'\0\0')
        return raw[:end].decode('utf-16-le')
    def float_call(entry,args=(),ecx=None,allowed=None):
        caller=0x50000200
        code=b''.join(b'\x68'+struct.pack('<I',x) for x in reversed(args))
        code+=b'\xe8'+struct.pack('<i',im.base+entry-(caller+len(code)+5))
        code+=b'\xd9\x1d'+struct.pack('<I',m.output)+b'\xc3'
        m.uc.mem_write(caller,code);m.uc.ctl_remove_cache(caller,caller+len(code))
        run(caller-im.base,ecx=ecx,allowed=[(caller-im.base,caller-im.base+len(code))]+allowed)
        return m.f(m.output)

    # Actual native sentinel loop, not a Python reimplementation of the table.
    for row in contract['icons'] + [dict(kind_id=x,frame=1) for x in (0,64,999,0xffffffff)]:
        reset();m.put(m.frame-0x238,m.record);m.put(m.record+0xc,row['kind_id'])
        run(0xc02c65,fragment=True,stops=[0xc02ccf],allowed=[(0xc02c65,0xc02ccf)])
        assert m.u32(m.frame-0x15c)==row['frame'],row
        case('native icon sentinel lookup',kind_id=row['kind_id'],frame=row['frame'])

    # Execute the enum registrar with only its registration and atexit services replaced.
    reset();seen=[]
    doc=json.loads((recover.HERE/'output/skill_enum.json').read_text('utf-8'))
    for t in doc['traces']:
        for i in t['instructions']:
            for value in re.findall(r'dword ptr \[(0x11d[0-9a-f]+)\]',i['operands']):
                m.put(int(value,0),0)
    def enum_register(x):
        seen.append((x.s(x.arg(0)),x.arg(1)));x.ret(0,8)
    m.stubs.update({0x61b750:lambda x:x.ret(m.snapshot),0xa5d3d0:enum_register,0x1092dd2:lambda x:x.ret()})
    run(0xa59a30,allowed=[(0xa59a30,0xa5ace1)])
    assert dict(seen)=={r['name']:r['value'] for r in contract['enums']},seen
    case('native skill enum registrar',registrations=len(seen))

    # setName returns a type-5 wide string. Cover all 3x3 slots and heap-backed Unicode.
    for job,set_id,text in [(j,s,f'J{j}S{s}') for j in range(3) for s in range(3)]+[(2,1,'装備セット名前テスト')]:
        reset();callback=m.context;args=m.snapshot;protocol=m.owner;got=[]
        m.put(callback+0x18,protocol);m.put(callback+0x10,args)
        for n,value in enumerate((job,set_id)):
            m.put(args+n*16+4,3);m.uc.mem_write(args+n*16+8,struct.pack('<d',value))
        field=protocol+8+0x634+job*0x54+set_id*0x1c
        encoded=text.encode('utf-16-le')+b'\0\0'
        if len(text)<8:
            m.uc.mem_write(field,encoded);m.put(field+0x14,7)
        else:
            m.put(field,m.record+0x6000);m.uc.mem_write(m.record+0x6000,encoded);m.put(field+0x14,16)
        m.put(field+0x10,len(text))
        def return_value(x):
            value=x.arg(0);got.append((x.u32(value+4),wide(x.u32(value+8))));x.ret(1,4)
        m.stubs[0xbaab30]=return_value
        run(0xd5c560,[callback],allowed=[(0xd5c560,0xd5c699)])
        assert got==[(5,text)],(job,set_id,got)
        case('native Select setName wide return',job=job,set=set_id,text=text)

    # Real effective cost, including weak-cost class branch, effect getters and mode multipliers.
    for cls in range(6):
        for team in (0,1):
            for category in (0,2):
                reset();actor=m.owner;effect=m.context;param=m.snapshot;env=m.record+0x400
                m.put(actor+0x40,cls);m.put(actor+0x38,team);m.put(actor+0x5c4,effect)
                m.put(param+0x40,category);m.f32(param+0x4c,40);m.f32(param+0x50,28)
                m.f32(effect+0xcc,.75);m.f32(effect+0xd0,.5)
                m.f32(env+0x4c,1.25);m.f32(env+0x50,.5)
                m.f32(im.base+0x1cd5864,1.5);m.f32(im.base+0x1cd5868,2)
                m.stubs.update({0x2b7b50:lambda x:x.ret(param),0x6862d0:lambda x:x.ret(param,4),
                                0x714610:lambda x:x.ret(env)})
                got=float_call(0x693950,[1],ecx=actor,allowed=[(0x693950,0x693a70),(0x6855f0,0x685624),(0x7147b0,0x71483a)])
                cost=28 if cls in (1,3,5) else 40
                want=f32(cost*.75)
                if category==2:want=f32(want*.5)
                want=f32(want*((1.25*1.5) if team==1 else (.5*2)))
                assert got==want,(cls,team,category,got,want)
                case('native effective AP cost',class_id=cls,team=team,category=category,cost=got)

    # Actual 64-bit shift helper and manager bit update, including protected transfers.
    shift=json.loads((recover.HERE/'output/shift64.json').read_text('utf-8'))
    shift_ranges=[(i['rva'],i['rva']+len(bytes.fromhex(i['bytes']))) for t in shift['traces'] for i in t['instructions']]
    for bit in (0,1,5,31,32,47,63):
        for initial in (0,0x123456789abcdef0):
            reset();m.uc.mem_write(m.record+0x5d8,struct.pack('<Q',initial))
            run(0x4edd90,[bit],allowed=[(0x4edd90,0x4eddeb)]+shift_ranges)
            got=struct.unpack('<Q',m.uc.mem_read(m.record+0x5d8,8))[0]
            assert got==initial|(1<<bit),(bit,hex(got))
            case('native disabled-gimmick mask update',bit=bit,initial=initial,result=got)

    # PlayerIsCreateBody resolves body then tests its presence; lookup is a service fixture.
    for body in (0,m.record):
        reset();m.stubs.update({0x5f9f40:lambda x:x.ret(m.record,0),0xe700:lambda x:x.ret(body)})
        got=run(0x4f14e0,[0],allowed=[(0x4f14e0,0x4f150d)])
        assert got==int(body!=0)
        case('native Tutorial body presence',body_present=bool(body),result=got)

    # Real five-slot weight sum and per-item branches; seed lookup/empty predicate are fixtures.
    for empty,missing in ((False,False),(True,False),(False,True)):
        reset();base=m.record+0xb24;offsets=(0x27c,0,0xd4,0x1a8,0x424);weights=(7,11,13,17,19)
        seeds={base+off:m.snapshot+n*0x200 for n,off in enumerate(offsets)}
        for (item,addr),w in zip(seeds.items(),weights):
            m.put(addr+0x194,w);m.uc.mem_write(item+4,b'\0' if empty else b'ITEM\0')
        m.stubs[0xa3b5e0]=lambda x:x.ret(0 if missing else seeds[x.ecx()])
        got=run(0xa55f80,allowed=[(0xa55f80,0xa55f99),(0xa3ed50,0xa3edc5),(0xa3d400,0xa3d441),(0xa3b7a0,0xa3b7f7)])
        want=0 if empty else 5 if missing else sum(weights)
        assert got==want,(got,want)
        case('native five-slot weight sum',empty=empty,missing_seed=missing,total=got)

    # Full force-position wrapper + setter + native angle reduction; only player lookup is a fixture.
    bits=lambda v:struct.unpack('<I',struct.pack('<f',v))[0]
    for degrees in (-64,0,90,270,360):
        reset();m.stubs[0x4eb840]=lambda x:x.ret(m.record)
        run(0x4f1960,[bits(16230.390625),bits(100),bits(-4021.990479),bits(degrees)],
            allowed=[(0x4f1960,0x4f19df),(0x63d750,0x63d7a6),(0x2c84f0,0x2c859c)])
        position=struct.unpack('<3f',m.uc.mem_read(m.record+0x34c,12))
        angle=m.f(m.record+0x358)
        assert position==tuple(map(f32,(16230.390625,100,-4021.990479)))
        want=(degrees+180)%360-180
        assert abs(angle-want*3.141592653589793/180)<1e-5,(degrees,angle,want)
        case('native Tutorial force-respawn position and heading',degrees=degrees,stored_radians=angle,position=position)

    # Record writer's real numeric conversions and GFx member names. GFx itself is a recording fixture.
    for team in (-1,0,1):
        reset();members=[];object_handle=m.record+0x8000;pos_handle=m.record+0x9000
        m.f32(m.record+0x18,123.25);m.f32(m.record+0x1c,999);m.f32(m.record+0x20,-456.5)
        m.put(m.record+0x24,team)
        m.put(m.record+0x30,m.snapshot);m.put(m.record+0x34,8);m.put(m.record+0x38,m.record+0xa000)
        def copy_value(x):
            dest=x.ecx();x.uc.mem_write(dest,bytes(x.uc.mem_read(x.arg(0),16)));x.ret(dest,4)
        def get_pos(x):
            assert x.s(x.arg(1))=='pos_'
            x.uc.mem_write(x.arg(2),struct.pack('<4I',m.snapshot,8,pos_handle,0));x.ret(1,16)
        def set_member(x):
            v=x.arg(2);typ=x.u32(v+4)
            value=struct.unpack('<d',x.uc.mem_read(v+8,8))[0] if typ==3 else x.u32(v+8)
            members.append((x.arg(0),x.s(x.arg(1)),typ,value));x.ret(1,16)
        m.stubs.update({0xbaab30:copy_value,0xf31720:get_pos,0xf2e560:set_member,0xf2e020:lambda x:x.ret(1,12)})
        run(0xd472c0,[m.snapshot,8,object_handle,0],allowed=[(0xd472c0,0xd47620)])
        assert members==[(pos_handle,'x',3,123.25),(pos_handle,'y',3,-456.5),
                         (object_handle,'team_',3,float(team)),(object_handle,'ref_',8,m.record+0xa000)],members
        case('native Select base record serializer',team=team,members=members,
             scope='Record X/Z fields to pos_.x/y; upstream world-to-map preparation remains separate')

    # appeal_ predicate reads four distinct bytes, not the intervening +29 byte.
    appeal=json.loads((recover.HERE/'output/tower_appeal.json').read_text('utf-8'))
    appeal_ranges=[(i['rva'],i['rva']+len(bytes.fromhex(i['bytes']))) for t in appeal['traces'] for i in t['instructions']]
    for mask in range(16):
        reset();state=m.snapshot;m.put(m.record+0x50,state)
        for n,off in enumerate((0x27,0x28,0x2a,0x2b)):m.byte(state+off,int(bool(mask&(1<<n))))
        m.byte(state+0x29,1)
        got=run(0xd55100,allowed=appeal_ranges)&255
        assert got==int(mask!=0),(mask,got)
        case('native appeal predicate',flags_mask=mask,ignored_29=1,result=got)

    # Camera angle zero is a real native mode, not an unset/default sentinel.
    for mode in range(5):
        reset();camera=m.owner;view=m.context;events=[]
        m.put(camera+0x44,view);m.put(view+0x168,99)
        m.stubs.update({0x4eb650:lambda x:x.ret(camera),
                        0x4cf280:lambda x:(events.append('rebuild'),x.ret())[1],
                        0x4cf5e0:lambda x:(events.append('notify'),x.ret())[1]})
        run(0x4f5770,[mode],allowed=[(0x4f5770,0x4f57bb)])
        got=run(0x4f57c0,allowed=[(0x4f57c0,0x4f5803)])
        assert got==mode and events==['rebuild','notify'],(mode,got,events)
        case('native camera mode setter and getter',mode=mode,events=events)
    reset();m.stubs[0x4eb650]=lambda x:x.ret(0)
    assert run(0x4f57c0,allowed=[(0x4f57c0,0x4f5803)])==0xffffffff
    case('native camera missing lookup returns minus one')

    # Native game-state getter preserves all states; setter returns the old state.
    for state in range(10):
        reset();m.put(im.base+0x1cd2a6c,state)
        got=run(0x4edd20,allowed=[(0x4edd20,0x4edd2a),(0x7138f0,0x7138fa)])
        assert got==state
        previous=run(0x713900,[4],allowed=[(0x713900,0x71391c)])
        assert previous==state and m.u32(im.base+0x1cd2a6c)==4
        case('native game-state getter/setter',state=state,new_state=4)
    reset();m.byte(im.base+0x1cd30c1,1);m.put(im.base+0x1cd2a6c,3)
    run(0x4ee360,allowed=[(0x4ee360,0x4ee36c)])
    assert m.uc.mem_read(im.base+0x1cd30c1,1)==b'\0' and m.u32(im.base+0x1cd2a6c)==3
    case('native disable-battle-start flag does not change game state')
    for entry,want in ((0x4ee010,9),(0x4ee020,10)):
        reset();events=[]
        def command_base(x):
            p=x.ecx();x.uc.mem_write(p,b'\0'*0x40);x.ret(p,4)
        def send_command(x):
            p=x.arg(0);events.append((x.u32(p+0x28),x.u32(p+0x2c),x.arg(1)));x.ret()
        m.stubs.update({0x6d5d60:command_base,0x6d5e30:send_command,0x2b0560:lambda x:x.ret()})
        run(entry,allowed=[(entry,entry+0xa),(0x713770,0x713823),(0x713830,0x7138e3)])
        assert events==[(want,0,0xfffffe00)],events
        case('native countdown command producer',entry=entry,command_id=want)
    reset();events=[];m.put(im.base+0x1cd2a6c,3)
    def battle_event(x):
        events.append((x.arg(0),x.arg(1)));x.ret(0,8)
    m.stubs.update({0x2b8fd0:lambda x:x.ret(m.owner),0x6e77d0:battle_event})
    run(0x4ee2f0,allowed=[(0x4ee2f0,0x4ee35d)])
    assert events==[(4,0)] and m.u32(im.base+0x1cd2a6c)==3
    case('native HUD battle-start wrapper emits event without directly advancing state',events=events)

    # Actual LerpFrame runtime handler and downstream scalar setter; no pose interpolation claim.
    for value in (-1.5,0,5,30):
        reset();context=m.owner;inner=m.context;animation=m.snapshot;state=m.record+0x7000
        m.f32(m.record+0x14,value);m.put(context+8,inner);m.put(inner+0x38,animation);m.put(animation+4,state)
        m.byte(state+0x64,1);m.f32(state+0x90,999)
        run(0xf0a8f0,[context],allowed=[(0xf0a8f0,0xf0a913),(0x2e67c0,0x2e67ed)])
        assert m.f(state+0x90)==value and m.uc.mem_read(state+0x64,1)==b'\0'
        case('native LerpFrame execution forwards exact scalar',value=value)

    result=dict(image_sha256=im.sha256,passed=len(cases),failed=0,cases=cases,
                scope='Bounded original x86 and explicit table/GFx/lookup fixtures; no runtime integration or live parity proof.')
    (recover.HERE/'output/native_execution.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n','utf-8')
    print(f'Native checks {len(cases)}/{len(cases)} PASS')

if __name__=='__main__':main()
