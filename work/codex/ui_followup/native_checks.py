"""Bounded original-x86 tests with explicit service/CRT/movie fixtures.

This never starts the client or original DLLs. Fragments are labelled: their
surrounding guards/lifecycle are not established by a fragment test.
"""
import importlib.util
import json
import math
from pathlib import Path
import struct
import sys
import recover
import reference_rules as rules

# Use the existing memory-mapped x86 harness, with this task's own outputs.
sys.path.insert(0,str(recover.ROOT/'work/codex/keyboard_recovery'))
spec=importlib.util.spec_from_file_location('_ui_hud_fixture',recover.ROOT/'work/codex/hud_recovery/native_checks.py')
fixture=importlib.util.module_from_spec(spec);spec.loader.exec_module(fixture)
Machine=fixture.Machine
from unicorn import x86_const as ux

def bits(f):return struct.unpack('<I',struct.pack('<f',f))[0]
def f32(f):return struct.unpack('<f',struct.pack('<f',f))[0]

def main():
    im=recover.resolver.Image();m=Machine(im);cases=[]
    actor=m.owner;buff=m.context;param=m.snapshot;pattern=m.record+0x28000
    def case(name,**details):cases.append(dict(name=name,passed=True,**details))
    def reset():
        m.uc.mem_write(0x50001000,b'\0'*0x70000);m.common()
    def run(entry,args=(),ecx=None,ranges=None,**kw):
        return m.run(entry,args=args,ecx=m.record if ecx is None else ecx,
                     allowed=ranges or [(entry,entry+0x1000)],**kw)
    def float_call(entry,args=(),ranges=None):
        # The caller stores the real x87 return to a float, avoiding any host
        # interpretation of Unicorn's extended-precision register encoding.
        caller=0x50000200;code=b''.join(b'\x68'+struct.pack('<I',x) for x in reversed(args))
        code+=b'\xe8'+struct.pack('<i',im.base+entry-(caller+len(code)+5))
        code+=b'\xd9\x1d'+struct.pack('<I',m.output)+b'\xc3'
        m.uc.mem_write(caller,code)
        m.uc.ctl_remove_cache(caller,caller+len(code))
        run(caller-im.base,ranges=[(caller-im.base,caller-im.base+len(code))]+(ranges or [(entry,entry+0xc0)]))
        return m.f(m.output)
    def float_service(value,pop=0):
        addr=0x50000300;m.f32(addr+32,value)
        m.uc.mem_write(addr,b'\xd9\x05'+struct.pack('<I',addr+32)+b'\xc2'+struct.pack('<H',pop))
        m.uc.ctl_remove_cache(addr,addr+9)
        return lambda x:x.uc.reg_write(ux.UC_X86_REG_EIP,addr)

    # Native rate picker. The dictionary lookup/iterator are explicit fixtures;
    # both native summation/filtering/normalization passes execute unchanged.
    for campaign in (False,True):
        for random_value,want_all,want_campaign in ((0,0,1),(.2,0,1),(.20001,1,1),(.5,1,2),(.9,2,2),(1,2,2)):
            reset();container=m.record+0x400;end=container+4;nodes=[];records=[]
            for i,(rate,flag) in enumerate(((20,False),(30,True),(50,True))):
                node=m.record+0x800+i*32;record=m.record+0x1000+i*0x100
                nodes.append(node);records.append(record);m.put(node,record)
                m.f32(record+0x3c,rate);m.byte(record+0x64,flag)
            m.put(container+0xc,nodes[0]);following=dict(zip(nodes,nodes[1:]+[end]))
            m.stubs.update({0xa577f0:lambda x:x.ret(container),
                            0x94d0:lambda x:x.ret(following[x.ecx()]),
                            0x942190:lambda x:x.ret(int(x.u32(x.arg(0)+4)!=x.u32(x.arg(1)+4)))})
            result=run(0xa57ba0,[0,bits(random_value),int(campaign)],ranges=[(0xa57ba0,0xa57e3a)])
            want=want_campaign if campaign else want_all
            assert result==records[want],(campaign,random_value,result,want)
            refs=[dict(index=i,rate_=rate,campaign_=flag) for i,(rate,flag) in enumerate(((20,False),(30,True),(50,True)))]
            assert rules.pick_pattern(refs,random_value,campaign)['index']==want
            case('native weighted pattern picker',campaign=campaign,random=random_value,index=want)

    # Real first-unlearned scan and category caps; table lookup/contains/append
    # fixtures model external storage, and record which skill the native picked.
    categories={1:0,2:1,3:2,4:0,5:1,6:2,7:0,8:1,9:2}
    def learn_fixture(owned=(),caps=(0,0,0),disabled=False):
        reset();learned=set(owned);picked=[]
        m.put(m.record+0x3c,actor);m.put(m.record+0x4c,buff)
        m.put(actor+0x40,0);m.put(m.record+0x334,pattern)
        for i in range(9):m.put(pattern+0x40+i*4,i+1)
        for off,value in zip((0x5e4,0x5f8,0x60c),caps):m.put(actor+off,value)
        m.byte(buff+0xd4,disabled)
        def lookup(x):
            skill=x.arg(0);p=param+skill*0x80;m.put(p+0x40,categories[skill]);x.ret(p,4)
        def append(x):
            skill=x.arg(0);category=categories[skill];off=(0x5e4,0x5f8,0x60c)[category]
            m.put(actor+off,m.u32(actor+off)+1);learned.add(skill);picked.append(skill);x.ret(0,4)
        m.stubs.update({0x2b7b50:lambda x:x.ret(param),0x6862d0:lookup,
                        0x695150:lambda x:x.ret(int(x.arg(0) in learned),4),0x6d1c90:append})
        return picked
    for owned,caps,disabled,want in (((),(0,0,0),False,[1]),((1,2),(1,1,0),False,[3]),
                                    ((),(3,0,0),False,[2]),((),(3,3,0),False,[3]),
                                    ((),(3,3,3),False,[]),((1,2,3,4,5,6,7,8,9),(0,0,0),False,[]),
                                    ((),(0,0,0),True,[])):
        picked=learn_fixture(owned,caps,disabled)
        run(0x63d1c0,ranges=[(0x63d1c0,0x63d33e),(0x685630,0x685644),(0x694ea0,0x694fd2)])
        assert picked==want,(picked,want)
        expected=rules.next_skill(list(range(1,10)),[[s for s in owned if categories[s]==i]+[-1]*max(0,caps[i]-sum(categories[s]==i for s in owned)) for i in range(3)],categories,disabled)
        assert picked==([] if expected is None else [expected])
        case('native next skill: learned/cap/disabled gates',owned=list(owned),caps=caps,disabled=disabled,picked=picked)

    # Initial learning loop fragment, including real learner and cap checks.
    # Its equipment-grant phase and following all-skills override are outside
    # this fragment and explicitly remain separate from the default schedule.
    for level,extra in ((1,0),(2,0),(3,0),(4,0),(5,0),(1,2),(5,3)):
        picked=learn_fixture();m.put(actor+0x34,level);m.put(actor+0x5b8,m.record);m.put(actor+0x5c4,buff);m.put(buff+0xc8,extra)
        m.put(m.frame-0x2a0,actor)
        run(0x692604,fragment=True,stops=[0x6926a7],ranges=[(0x692604,0x6926a7),(0x63d1c0,0x63d33e),(0x685630,0x685644),(0x6855d0,0x6855e4),(0x694ea0,0x694fd2)])
        assert picked==list(range(1,min(9,level+1+extra)+1)),picked
        case('native initial learning loop fragment',level=level,extra=extra,picked=picked)

    # Actual x87 cooldown-to-readiness calculation, all three category lists.
    for entry,list_off in ((0x63b4b0,0x5d8),(0x63b570,0x5ec),(0x63b630,0x600)):
        for duration,remaining,want in ((10,10,0),(10,5,.5),(10,0,1),(0,12,1),(10,12,-.2),(3,2,1/3)):
            reset();m.put(m.record+0x3c,actor);m.put(actor+list_off,7)
            m.f32(m.record+0x64+7*4,remaining);m.f32(param+0x54,duration)
            m.stubs.update({0x2b7b50:lambda x:x.ret(param),0x6862d0:lambda x:x.ret(param,4)})
            got=float_call(entry,[0]);assert math.isclose(got,want,abs_tol=1e-6),(got,want)
            assert got==rules.readiness(duration,remaining)
            case('native cooldown readiness',entry=hex(entry),duration=duration,remaining=remaining,result=got)
    for ap,cost,want in ((19,20,0),(20,20,1),(21,20,1),(0,0,1)):
        reset();m.put(m.record+0x3c,actor);m.f32(actor+0x4c,ap)
        m.stubs[0x693950]=float_service(cost,4)
        got=run(0x63b170,[7],ranges=[(0x63b170,0x63b1bd),(0x40000300,0x40000309)])&0xff
        assert got==want
        case('native AP affordability boundary with supplied effective cost',ap=ap,cost=cost,available=got)
    for dt in (0,.125,3):
        reset();m.put(m.frame-0x390,m.record);m.put(m.frame+0x10,param);m.f32(param+8,dt)
        for i in range(64):m.f32(m.record+0x64+4*i,i/32)
        run(0x63c334,fragment=True,stops=[0x63c3bb],ranges=[(0x63c334,0x63c3bb)])
        for i in range(64):assert math.isclose(m.f(m.record+0x64+4*i),max(0,f32(i/32-dt)),abs_tol=1e-7)
        case('native 64 cooldown decrement/clamp fragment',dt=dt)

    # Writer searches all nine HUD cells, and updates first matching id only.
    for cell_index in (0,4,8):
        reset();panel=m.record;m.put(actor+0x55cc,panel)
        m.stubs[0xbf2eb0]=lambda x:x.ret(actor,4)
        for i in range(9):
            row,col=divmod(i,3);cell=panel+0x3cf8+row*0xb718+col*0x3d08;m.put(cell+0xc,i+1);m.f32(cell+0x3cd4,-1)
        run(0xbf38c0,[0,cell_index+1,bits(.375)],ranges=[(0xbf38c0,0xbf3983)])
        for i in range(9):
            row,col=divmod(i,3);cell=panel+0x3cf8+row*0xb718+col*0x3d08
            assert m.f(cell+0x3cd4)==(.375 if i==cell_index else -1)
        case('native HUD skill readiness writer',cell=cell_index,value=.375)

    for numerator,denominator in ((1,1),(2,1),(.5,2)):
        reset();m.put(m.record+0x5a0,param);m.put(m.record+0x5ac,0);m.put(m.record+0x5b0,1)
        m.f32(param,numerator);m.f32(param+4,denominator);m.put(m.frame-0x2d0,m.record)
        run(0xbd80cf,fragment=True,stops=[0xbd811c],ranges=[(0xbd80cf,0xbd811c)])
        assert m.f(m.frame-0x20)==f32(numerator/denominator)
        case('native map zoom ratio fragment',numerator=numerator,denominator=denominator,result=m.f(m.frame-0x20))
    for mode in (0,1):
        reset();run(0xbd7f50,[mode],ranges=[(0xbd7f50,0xbd7f73)])
        assert m.uc.mem_read(m.record+0x5e8,1)==bytes([mode]);assert m.uc.mem_read(m.record+0x614,1)==b'\1'
        case('native map orientation mode setter',mode=mode)

    # Message filtering: mask must intersect; otherwise allow-all or any ID
    # intersection across two four-entry arrays. This is not event generation.
    for filter_mask,event_mask,allow,filter_ids,event_ids,want in (
        (0,1,1,[],[],0),(1,2,1,[],[],0),(1,1,1,[],[],1),
        (1,1,0,[7],[7],1),(1,1,0,[7],[8],0),(1,1,0,[-1,-1,-1,42],[42],1)):
        reset();m.byte(param,filter_mask);m.byte(m.record+0x1c,event_mask);m.byte(m.record+0x1d,allow)
        for i in range(4):m.put(param+4+i*4,event_ids[i] if i<len(event_ids) else -1);m.put(m.record+0x20+i*4,filter_ids[i] if i<len(filter_ids) else -1)
        got=run(0xbd4500,[param],ranges=[(0xbd4500,0xbd45c7)])&0xff;assert got==want
        case('native message mask/participant filter',filter_mask=filter_mask,event_mask=event_mask,allow_all=allow,result=got)

    # The Select callback context owns +18 -> protocol; protocol+8 is the
    # snapshot. Native return values are copied by an explicit GFx fixture.
    for entry,off in ((0xd5e730,0x61c),(0xd5e800,0x620),(0xd5c490,0x62c)):
        for value in (-1,0,180,123456):
            reset();m.put(param+0x18,buff);m.put(buff+8+off,value);returns=[]
            def capture(x):returns.append(bytes(x.uc.mem_read(x.arg(0),16)));x.ret(0,4)
            m.stubs[0xbaab30]=capture
            run(entry,[param],ranges=[(entry,entry+0xd0)])
            assert len(returns)==1
            kind=struct.unpack_from('<I',returns[0],4)[0];number=struct.unpack_from('<d',returns[0],8)[0]
            assert (kind,number)==(3,float(value)),(kind,number)
            case('native Select protocol Number getter',entry=hex(entry),source_offset=hex(off),value=number,type=kind)

    # Protected 16-argument wrapper: execute original scattered instructions,
    # stopping at the movie virtual +5C boundary. A fixture replaces only the
    # C++ array constructor and movie handle acquisition. Every argument's
    # conversion and position comes from the native wrapper itself.
    reset();movie=m.record+0x2000;handle=m.record+0x2100
    m.put(handle,movie);m.put(movie,m.record+0x2200)
    def vector_ctor(x):
        dst,size,count=x.arg(0),x.arg(1),x.arg(2)
        assert (size,count)==(16,16)
        x.uc.mem_write(dst,b'\0'*(size*count));x.ret(0,20)
    def movie_handle(x):m.put(x.arg(0),movie);x.ret(x.arg(0),4)
    m.stubs.update({0x1092ed0:vector_ctor,0xba28d0:movie_handle})
    files=('result_total_data.json','result_data16.json')
    ranges=[]
    for name in files:
        doc=json.loads((recover.HERE/'output'/name).read_text('utf-8'))
        for trace in doc['traces']:
            ranges.extend((i['rva'],i['rva']+len(bytes.fromhex(i['bytes']))) for i in trace['instructions'])
    args=[im.base+0x13f0148]
    for i in range(16):
        at=param+i*16;m.put(at,1001+i);m.put(at+4,0);args.append(at)
    run(0xd3d050,args,ranges=ranges,stops=[0x2dafc3])
    sp=m.uc.reg_read(ux.UC_X86_REG_ESP);name=m.u32(sp);array=m.u32(sp+8);count=m.u32(sp+12)
    assert (name,count)==(im.base+0x13f0148,16)
    values=[]
    for i in range(16):
        kind=m.u32(array+i*16+4);value=struct.unpack('<d',m.uc.mem_read(array+i*16+8,8))[0]
        assert (kind,value)==(3,1001+i),(i,kind,value);values.append(value)
    case('native protected result wrapper preserves 16 Number arguments',values=values,movie_virtual_offset='0x5C')

    reset();ranges=[]
    for name in ('tutorial_mission7.json','tutorial_call7.json'):
        doc=json.loads((recover.HERE/'output'/name).read_text('utf-8'))
        for trace in doc['traces']:
            ranges.extend((i['rva'],i['rva']+len(bytes.fromhex(i['bytes']))) for i in trace['instructions'])
    def tutorial_vector_ctor(x):
        dst,size,count=x.arg(0),x.arg(1),x.arg(2);assert (size,count)==(16,7)
        x.uc.mem_write(dst,b'\0'*(size*count));x.ret(0,20)
    m.stubs[0x1092ed0]=tutorial_vector_ctor
    ptrs=[]
    for i,value in enumerate((2,im.base+0x13e63f0,im.base+0x13e6414,im.base+0x13e6304,im.base+0x139b5b4,1,0)):
        at=param+i*16;m.put(at,value);ptrs.append(value if 1<=i<=4 else at)
    run(0xc24f10,[im.base+0x13e630c]+ptrs,ranges=ranges,stops=[0x4ffec6])
    at=m.uc.reg_read(ux.UC_X86_REG_EBP)-0x84
    actual=[]
    for i in range(7):
        kind=m.u32(at+i*16+4)
        value=struct.unpack('<d',m.uc.mem_read(at+i*16+8,8))[0] if kind==3 else m.u32(at+i*16+8)
        actual.append((kind,value))
    expected=[(3,2)]+[(4,x) for x in (im.base+0x13e63f0,im.base+0x13e6414,im.base+0x13e6304,im.base+0x139b5b4)]+[(3,1),(3,0)]
    assert actual==expected,actual
    case('native tutorial wrapper builds seven values; eighth movie parameter omitted',types=[x[0] for x in actual],boundary='Stop before final unavailable raw invoke continuation 0x24A7300')

    # Native name-token parsing/color selection. Only CRT string operations and
    # player lookup are fixtures; the original parser chooses the colors and
    # assembles the actual markup. Short well-formed tokens stay below its
    # fixed-size temporary buffers; malformed-token safety is not claimed.
    def wide(a):
        chars=[]
        for i in range(4096):
            pair=bytes(m.uc.mem_read(a+2*i,2))
            if pair==b'\0\0':return b''.join(chars).decode('utf-16-le')
            chars.append(pair)
        raise AssertionError('wide fixture bound')
    for have_player,team,nickname,source,expected in (
        (False,0,'','[B:Alice] beat [W:Bob]','<font color=\'#ffffff\'>Alice</font> beat <font color=\'#ffffff\'>Bob</font>'),
        (True,0,'Self','[B:Alice] beat [W:Bob]','<font color=\'#2dc6ff\'>Alice</font> beat <font color=\'#ff5c5c\'>Bob</font>'),
        (True,1,'Self','[B:Alice] beat [W:Bob]','<font color=\'#ff5c5c\'>Alice</font> beat <font color=\'#2dc6ff\'>Bob</font>'),
        (True,1,'Self','[B:Self] fell','<font color=\'#f0f020\'>Self</font> fell'),
        (True,1,'Selfish','[B:Self] fell','<font color=\'#f0f020\'>Self</font> fell'),
        (True,0,'Self','Plain text','Plain text')):
        reset();m.uc.mem_write(param,source.encode('utf-16-le')+b'\0\0');m.put(actor+0x3c,team)
        m.uc.mem_write(actor+0x4c,nickname.encode('utf-16-le')+b'\0\0')
        def memzero(x):x.uc.mem_write(x.arg(0),bytes([x.arg(1)&255])*x.arg(2));x.ret(x.arg(0))
        def compare(x):
            n=x.arg(2);a=bytes(x.uc.mem_read(x.arg(0),2*n));b=bytes(x.uc.mem_read(x.arg(1),2*n))
            x.ret((a>b)-(a<b))
        def format_wide(x,n):
            dst,capacity,fmt=x.arg(0),x.arg(1),wide(x.arg(2));args=tuple(wide(x.arg(3+i)) for i in range(n))
            value=fmt%args;assert len(value)<capacity
            x.uc.mem_write(dst,value.encode('utf-16-le')+b'\0\0');x.ret(len(value))
        m.stubs.update({0x5f9e60:lambda x:x.ret(param),0xe700:lambda x:x.ret(actor if have_player else 0),
                        0x2eef90:lambda x:x.ret(actor),0x10939b0:memzero,0x1098121:compare,
                        0x716b80:lambda x:format_wide(x,1),0x716bb0:lambda x:format_wide(x,3)})
        run(0x716780,[param,0,m.output],ranges=[(0x716780,0x716b7b)])
        got=wide(m.output);assert got==expected,(got,expected)
        assert got==rules.format_log_names(source,team if have_player else None,nickname)
        case('native kill-log token color/format',player=have_player,team=team,nickname=nickname,input=source,output=got)

    report=dict(image_sha256=im.sha256,passed=len(cases),failed=0,cases=cases,
                boundary='Only whitelisted original x86 routines/fragments. Explicit fixtures replace lookup, storage, CRT, GFx and OS-independent services. No client/DLL execution or live/pixel parity claim.')
    (recover.HERE/'output/native_execution.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
    print(f"PASS {len(cases)}/{len(cases)} bounded native cases")

if __name__=='__main__':main()
