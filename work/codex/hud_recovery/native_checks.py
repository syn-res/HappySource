"""Bounded original x86 HUD checks with recording movie/service fixtures.

Unicorn runs only selected original routines. No client, OS or DLL executes.
Every external call must have an explicit stub; unexpected execution fails.
"""
import json
import importlib.util
import math
import struct
import sys
import recover

sys.path.insert(0,str(recover.ROOT/'work/codex/keyboard_recovery'))
_spec=importlib.util.spec_from_file_location('_hw_keyboard_native_fixture',recover.ROOT/'work/codex/keyboard_recovery/native_checks.py')
_fixture=importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_fixture)
BaseMachine=_fixture.Machine
from unicorn import x86_const as ux

class Machine(BaseMachine):
    def __init__(self,image):
        super().__init__(image)
        self.record=0x50010000
        self.owner=0x50050000
        self.context=0x50060000
        self.snapshot=0x50061000
        self.events=[]
    def f(self,a):return struct.unpack('<f',self.uc.mem_read(a,4))[0]
    def s(self,a):return bytes(self.uc.mem_read(a,256)).split(b'\0')[0].decode('ascii')
    def ecx(self):return self.uc.reg_read(ux.UC_X86_REG_ECX)
    def event(self,name,pop=0,**data):
        self.events.append(dict(name=name,this=self.ecx()-self.record,**data));self.ret(1,pop)
    def common(self):
        self.events=[]
        self.stubs={
            0x1092ca0:lambda x:x.ret(),
            0xf325a0:lambda x:x.ret(x.ecx()),
            0xba1220:lambda x:x.ret(),
            0xf2be90:lambda x:x.ret(),0xf2bea0:lambda x:x.ret(),
            0xc09b60:lambda x:x.event('commit_display'),
            0xc0a410:lambda x:x.event('advance',4,dt=x.f(x.uc.reg_read(ux.UC_X86_REG_ESP)+4)),
            0xc0a7c0:lambda x:x.display(),
            0xc0ae70:lambda x:x.event('frame_range',12,start=x.arg(0),end=x.arg(1),speed=x.f(x.uc.reg_read(ux.UC_X86_REG_ESP)+12)),
            0xc0af50:lambda x:x.event('play_flag',4,value=x.arg(0)),
            0xc0ad60:lambda x:x.event('goto_frame',4,frame=x.arg(0)),
        }
    def display(self):
        a=self.arg(0)
        self.event('display',4,flags=struct.unpack('<H',self.uc.mem_read(a+0xe0,2))[0],
                   xscale=struct.unpack('<d',self.uc.mem_read(a+0x18,8))[0],
                   yscale=struct.unpack('<d',self.uc.mem_read(a+0x20,8))[0])
    def clear(self):self.uc.mem_write(self.record,b'\0'*0x30000)

def main():
    image=recover.resolver.Image();m=Machine(image);cases=[]
    def case(name,**data):cases.append(dict(name=name,passed=True,**data))
    def run(entry,args=(),end=None):
        return m.run(entry,args=args,ecx=m.record,allowed=[(entry,end or entry+0x1000)])
    bits=lambda f:struct.unpack('<I',struct.pack('<f',f))[0]

    # Generic gauge setters preserve raw input, cap display width at 250,
    # and generate distinct scales for fill/background/flash geometry.
    for v in (0,25,100,250,400,-5):
        m.clear();m.common();m.f32(m.record+0xc,-99)
        run(0xbd0310,[bits(v)],0xbd0410)
        assert m.f(m.record+0xc)==v
        assert m.f(m.record+0x10)==min(v,250)
        assert len(m.events)==1 and m.events[0]['flags']==8
        assert m.events[0]['this']==0x30
        assert m.events[0]['xscale']==min(v,250)
        case('native gauge fill setter',input=v,display=m.events[0]['xscale'])
    for v in (25,100,250,400):
        m.clear();m.common();m.f32(m.record+0x18,-99)
        run(0xbd0410,[bits(v)],0xbd0570)
        cap=min(v,250)
        assert m.f(m.record+0x1c)==cap
        assert math.isclose(m.f(m.record+0x20),(8.5*cap-40)/8.1,rel_tol=1e-6)
        assert math.isclose(m.f(m.record+0x28),(8.5*cap+50)/9,rel_tol=1e-6)
        assert len(m.events)==1 and m.events[0]['this']==0xa40
        case('native gauge maximum geometry',input=v,cap=cap,background_scale=m.f(m.record+0x20),flash_scale=m.f(m.record+0x28))
    for current,trail,delay,dt,want,want_delay in ((100,75,2,.016,100,0),
                                                 (50,100,.49,.02,100,.51),
                                                 (50,100,.5,.02,99.75,.5),
                                                 (49.9,50,.6,1,49.75,.6)):
        m.clear();m.common();m.f32(m.record+0x10,current);m.f32(m.record+0x24,trail)
        m.f32(m.record+0x1c,250);m.f32(m.record+8,delay)
        run(0xbcfea0,[bits(dt)],0xbd0160)
        assert math.isclose(m.f(m.record+0x24),want,abs_tol=1e-4)
        assert math.isclose(m.f(m.record+8),want_delay,abs_tol=1e-4)
        case('native damage trail',current=current,trail=trail,delay=delay,dt=dt,result=want,timer=want_delay)
    m.clear();m.common();run(0xbd0590,end=0xbd0600)
    assert m.events==[dict(name='frame_range',this=0xf50,start=1,end=60,speed=60)]
    assert m.uc.mem_read(m.record+0xf48,1)==b'\1' and m.uc.mem_read(m.record+0xf98,1)==b'\1'
    case('native maximum-increase flash frames 1 through 60')

    # HPMP outer update: controlled snapshot. Value setters are recorded stubs,
    # so this establishes source offsets/order/visibility, not those services.
    def hpmp_fixture(hidden_a=0,hidden_b=0,enabled=1,suppressed=0):
        m.clear();m.common()
        m.put(m.owner+8,m.snapshot);m.f32(m.context+0x44,.125)
        for off,v in ((0x20,87.5),(0x24,42),(0x2c,.625),(0xd4,100),(0xd8,120)):m.f32(m.snapshot+off,v)
        m.put(m.snapshot+0x28,3);m.put(m.snapshot+0x3c,99)
        m.byte(m.snapshot+0xe5,hidden_a);m.byte(m.snapshot+0xe6,hidden_b)
        m.put(m.record+8,enabled);m.byte(m.record+0xc,suppressed)
        m.stubs.update({0xbd3020:lambda x:x.ret(1),0xbecf30:lambda x:x.ret(1),
                        0xbd0310:lambda x:x.event('gauge_value',4,value=x.f(x.uc.reg_read(ux.UC_X86_REG_ESP)+4)),
                        0xbd0b70:lambda x:x.event('exp',4,value=x.f(x.uc.reg_read(ux.UC_X86_REG_ESP)+4)),
                        0xbd1060:lambda x:x.event('level',4,value=x.arg(0)),
                        0xbd0570:lambda x:x.ret(), # return value consumed via x87; force max-update paths via exact getters below
                        0xbd0410:lambda x:x.event('gauge_max',4,value=x.f(x.uc.reg_read(ux.UC_X86_REG_ESP)+4)),
                        0xbd0590:lambda x:x.event('gauge_flash'),
                        0xbd30d0:lambda x:x.event('sync_level'),
                        0xbcfea0:lambda x:x.event('tick_gauge',4,dt=x.f(x.uc.reg_read(ux.UC_X86_REG_ESP)+4)),
                        0xbd0f80:lambda x:x.event('tick_level',4,dt=x.f(x.uc.reg_read(ux.UC_X86_REG_ESP)+4)),
                        0xbd1e10:lambda x:x.event('tick_status',4,source=x.arg(0))})
        # Run the real scalar getter returning float through ST0.
        del m.stubs[0xbd0570]
        m.run(0xbd2b70,args=[m.context,m.owner],ecx=m.record,
              allowed=[(0xbd2b70,0xbd2edb),(0xbd0570,0xbd0590)])
        return m.uc.mem_read(m.record+0x58,1)[0]
    for args,visible in (((0,0,1,0),1),((1,0,1,0),0),((0,1,1,0),0),((0,0,0,0),0),((0,0,1,1),0)):
        assert hpmp_fixture(*args)==visible
        values=[e for e in m.events if e['name'] in ('gauge_value','exp','level')]
        assert bool(values)==bool(visible)
        if visible:assert [(e['this'],e['value']) for e in values]==[(0x518,87.5),(0x1e78,42),(0x37d8,.625),(0x5620,3)]
        assert [e['name'] for e in m.events][-5:]==['sync_level','tick_gauge','tick_gauge','tick_level','tick_status']
        case('native HPMP feed/visibility',snapshot_flags=args[:2],enabled=args[2],suppressed=args[3],visible=visible)

    # State dispatcher uses strict <10 / <60, zero uses normal digits.
    for seconds,state,method in ((-1,4,0xc09210),(0,1,0xc09000),(1,3,0xc08b90),(9,3,0xc08b90),
                                 (10,2,0xc08df0),(59,2,0xc08df0),(60,1,0xc09000),(900,1,0xc09000)):
        m.clear();m.common();m.put(m.record+0x10,seconds)
        m.stubs[0xc09680]=lambda x:x.ret(1)
        for target in (0xc09210,0xc09000,0xc08b90,0xc08df0):
            m.stubs[target]=lambda x,t=target:x.event('timer_branch',0 if t==0xc09210 else 4,target=t)
        run(0xc08a00,[m.context],0xc08b90)
        assert m.events[0]['target']==method
        case('native timer threshold',seconds=seconds,state=state,target=hex(method))
    for entry,state in ((0xc09000,1),(0xc08df0,2),(0xc08b90,3),(0xc09210,4)):
        m.clear();m.common()
        m.stubs[0xc09400]=lambda x:x.event('digits',16,minutes_target=x.arg(0)-x.record,ones_target=x.arg(1)-x.record,tens_target=x.arg(2)-x.record,seconds=x.arg(3))
        run(entry,[] if state==4 else [9],{1:0xc09210,2:0xc09000,3:0xc08df0,4:0xc09400}[state])
        got=m.u32(m.record+0xc)
        assert got==state,(entry,got)
        wrappers=(0x520,0xa28,0xf30,0x1438,0x1940,0x1e48,0x2350,0x2858,0x2d60,0x3268,0x3770)
        visible=[off for off in wrappers if m.uc.mem_read(m.record+off+0x48,1)[0]]
        expected={1:[0xa28,0xf30,0x1438],2:[0x1940,0x1e48,0x2350],
                  3:[0x1940,0x1e48,0x2350,0x2858,0x2d60,0x3268,0x3770],4:[0x520]}[state]
        assert visible==expected,(state,visible,expected)
        digit_calls=[{**e,'tens_target':None if e['tens_target']==-m.record else e['tens_target']} for e in m.events if e['name']=='digits']
        case('native timer state visibility',state=state,digit_calls=digit_calls,
             visible_wrapper_offsets=visible)
    # Observe original arithmetic before formatting/native string services.
    for seconds,want in ((0,(0,0,0)),(59,(0,5,9)),(60,(1,0,0)),(125,(2,0,5)),(6000,(100,0,0))):
        m.clear();m.common()
        m.run(0xc09400,args=[m.output,m.output+0x20,m.output+0x40,seconds],ecx=m.record,
              allowed=[(0xc09400,0xc09472)],stops=[0xc09472])
        fp=m.uc.reg_read(ux.UC_X86_REG_EBP)
        got=tuple(m.u32(fp+off) for off in (-0x1c,-0x14,-0x18))
        assert got==want
        case('native timer minute/tens/ones arithmetic',seconds=seconds,digits=got)

    # Original snapshot arithmetic, starting at a verified instruction reached
    # from BEAEA0. Only level threshold lookup is a controlled service fixture.
    thresholds={1:0,2:100,3:250,4:450,5:700,6:0x7fffffff}
    for level,exp,want in ((1,25,.25),(2,175,.5),(3,300,.25),(4,800,1),(5,900,1)):
        m.clear();m.common();m.put(m.frame-0x150,m.record)
        m.put(m.record+0xd0,m.owner);m.f32(m.record+0xd4,200);m.f32(m.record+0xd8,100)
        m.f32(m.owner+0x48,150);m.f32(m.owner+0x4c,75);m.put(m.owner+0x50,exp)
        m.put(m.record+0x28,level);m.put(m.record+0x30,10)
        m.stubs[0x688420]=lambda x:x.ret(thresholds[x.arg(0)])
        m.run(0xbeb521,allowed=[(0xbeb521,0xbeb798)],stops=[0xbeb793],fragment=True)
        assert m.f(m.record+0x20)==150 and m.f(m.record+0x24)==75
        assert m.f(m.record+0x18)==.75 and m.f(m.record+0x1c)==.75
        assert math.isclose(m.f(m.record+0x2c),want,abs_tol=1e-6)
        assert m.u32(m.record+0x38)==exp-10
        case('native player HUD snapshot arithmetic',level=level,exp=exp,progress=want,raw_hp=150,raw_ap=75,ratio_hp=.75,ratio_ap=.75)

    # Native steady skill masks, independently of the as-yet-untraced writer of
    # availability field +3CD4. Do not call the learning roulette a cooldown.
    for ratio in (-1,0,.25,.99,1,1.5):
        m.clear();m.common();m.put(m.record+0x3ce0,0);m.put(m.record+0xc,123)
        m.f32(m.record+0x3cd4,ratio)
        m.stubs[0xbfe590]=lambda x:x.event('colour_multiplier',0)
        m.run(0xc016d0,args=[bits(.016),1,0],ecx=m.record,allowed=[(0xc016d0,0xc01d40)])
        masks=[e for e in m.events if e['name']=='display']
        assert len(masks)==2
        assert [e['this'] for e in masks]==[0x1e40,0x2348]
        expected_scale=100 if ratio<=0 or ratio>=1 else 100*ratio
        assert all(e['flags']==24 and e['xscale']==100 and math.isclose(e['yscale'],expected_scale,abs_tol=1e-4) for e in masks),(ratio,masks)
        case('native steady skill availability masks',ratio=ratio,yscale=masks[0]['yscale'])

    # Native minimap affine primitive, tested with rotation/translation as well
    # as scale. Game ownership/visibility filters are outside this primitive.
    for matrix,point in (((2,0,10,0,-3,20),(4,5)),((0,-1,3,1,0,-4),(10,-2))):
        m.common()
        m.uc.mem_write(m.record,struct.pack('<6f',*matrix));m.uc.mem_write(m.owner,struct.pack('<2f',*point))
        m.run(0xf392e0,args=[m.output,m.owner],ecx=m.record,allowed=[(0xf392e0,0xf3930f)])
        actual=struct.unpack('<2f',m.uc.mem_read(m.output,8))
        want=(matrix[0]*point[0]+matrix[1]*point[1]+matrix[2],matrix[3]*point[0]+matrix[4]*point[1]+matrix[5])
        assert actual==want
        case('native minimap affine',matrix=matrix,point=point,output=actual)
    for point,dist2,limit2,want,clamped in (((30,40),2500,400,(12,16),True),((3,4),25,400,(3,4),False),((20,0),400,400,(20,0),False)):
        m.clear();m.common();m.f32(m.record+0x5d8,20)
        m.uc.mem_write(m.output,struct.pack('<2f',*point))
        m.run(0xbd4850,args=[m.output,m.record,bits(dist2),bits(limit2)],allowed=[(0xbd4850,0xbd49b0),(0xbd45d0,0xbd4610)])
        actual=struct.unpack('<2f',m.uc.mem_read(m.output,8))
        assert all(math.isclose(a,b,abs_tol=1e-5) for a,b in zip(actual,want))
        assert bool(m.uc.reg_read(ux.UC_X86_REG_EAX)&255)==clamped
        case('native minimap edge clamp',point=point,distance_squared=dist2,limit_squared=limit2,output=actual,clamped=clamped)

    result=dict(image_sha256=image.sha256,execution='bounded original x86 with explicit recording fixtures; not the client',
                passed=len(cases),cases=cases)
    (recover.HERE/'output/native_checks.json').write_text(json.dumps(result,indent=2)+'\n','utf-8')
    print(f'{len(cases)} native HUD checks PASS')

if __name__=='__main__':main()
