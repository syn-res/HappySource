"""Bounded original-x86 checks; no OS, client, DLL or filesystem code runs.

Only explicitly listed original routines execute. Host/config/singleton services
are controlled stubs. These tests prove those bounded paths, not a live client.
"""
from __future__ import annotations
import hashlib
import json
import math
import struct
import sys
import recover
from extract_contract import extract, launcher_contract

sys.path.insert(0,str(recover.ROOT/'work/codex/unpack/static/deps'))
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn import x86_const as ux

class Machine:
    def __init__(self,image):
        self.image=image
        self.uc=Uc(UC_ARCH_X86,UC_MODE_32)
        self.uc.mem_map(image.base,(image.pe.OPTIONAL_HEADER.SizeOfImage+4095)&~4095)
        self.uc.mem_write(image.base,image.pe.get_memory_mapped_image())
        self.uc.mem_map(0,4096) # FS:[0] exception chain, no exception handler executes.
        self.uc.mem_map(0x50000000,0x100000)
        self.stop=0x50000100
        self.stack=0x500f0000
        self.frame=0x500e0000
        self.record=0x50001000
        self.manager=0x50002000
        self.keys=0x50004000
        self.mouse=0x50006000
        self.output=0x50007000
        self.owner=0x50008000
        self.misc=0x50009000
        self.allowed=[]
        self.stubs={}
        self.stops=set()
        self.uc.hook_add(UC_HOOK_CODE,self.hook)
    def u32(self,a):return struct.unpack('<I',self.uc.mem_read(a,4))[0]
    def put(self,a,n):self.uc.mem_write(a,struct.pack('<I',n&0xffffffff))
    def byte(self,a,n):self.uc.mem_write(a,bytes([n]))
    def f32(self,a,n):self.uc.mem_write(a,struct.pack('<f',n))
    def ret(self,result=0,pop=0):
        sp=self.uc.reg_read(ux.UC_X86_REG_ESP)
        target=self.u32(sp)
        self.uc.reg_write(ux.UC_X86_REG_EAX,result&0xffffffff)
        self.uc.reg_write(ux.UC_X86_REG_ESP,sp+4+pop)
        self.uc.reg_write(ux.UC_X86_REG_EIP,target)
    def arg(self,n):return self.u32(self.uc.reg_read(ux.UC_X86_REG_ESP)+4+n*4)
    def hook(self,uc,address,size,user):
        self.count+=1
        rva=address-self.image.base
        if address==self.stop or rva in self.stops:
            self.ended=rva if rva in self.stops else 'return'
            uc.emu_stop()
        elif rva in self.stubs:self.stubs[rva](self)
        elif not any(lo<=rva<hi for lo,hi in self.allowed):
            raise AssertionError(f'Unapproved native execution {rva:#x}')
    def run(self,entry,args=(),ecx=0,allowed=(),stops=(),fragment=False):
        self.allowed=list(allowed)
        self.stops=set(stops)
        self.count=0
        self.ended=None
        self.put(0,0)
        self.put(self.stack,self.stop)
        for n,x in enumerate(args):self.put(self.stack+4+n*4,x)
        self.uc.reg_write(ux.UC_X86_REG_ESP,self.stack)
        self.uc.reg_write(ux.UC_X86_REG_EBP,self.frame if fragment else 0)
        self.uc.reg_write(ux.UC_X86_REG_ECX,ecx)
        self.uc.emu_start(self.image.base+entry,0,count=100000)
        assert self.ended is not None,'Instruction bound reached'
        return self.uc.reg_read(ux.UC_X86_REG_EAX)

def main():
    image=recover.resolver.Image()
    fields=extract(image)
    launcher=launcher_contract(image,fields)
    m=Machine(image)
    cases=[]
    def case(name,**details):cases.append(dict(name=name,passed=True,**details))
    m.run(0x85c320,ecx=m.record,allowed=[(0x85c320,0x85c544)])
    ctor_bytes=bytes(m.uc.mem_read(m.record,0x100))
    for row in fields:
        at=m.record+row['offset']
        if row['name']=='skillChange_WheelDelay':
            actual=struct.unpack('<f',m.uc.mem_read(at,4))[0]
        else:actual=int.from_bytes(m.uc.mem_read(at,row['width']),'little')
        assert actual==row['value'],row
    case('45 constructor fields independently match original x86 stores',fields=45)

    # Sentinel values distinguish every index, including the out-of-struct-order
    # specialAttack index 37. The native cache deliberately snapshots only once.
    for row in fields:
        value=0x1000+row['offset']
        if row['width']==1:m.byte(m.record+row['offset'],1)
        elif row['name']=='skillChange_WheelDelay':m.f32(m.record+row['offset'],17.75)
        else:m.put(m.record+row['offset'],value)
    m.put(image.base+0x1d84c0c,0)
    for row in fields:
        got=m.run(0xa1b0e0,args=[row['display_index']],ecx=m.record,allowed=[(0xa1b0e0,0xa1b3b0)])
        want=1 if row['width']==1 else 17 if row['name']=='skillChange_WheelDelay' else 0x1000+row['offset']
        assert got==want,(row,got,want)
        case('native indexed getter '+row['name'],index=row['display_index'],value=got)
    m.put(m.record+0x40,0x7777)
    assert m.run(0xa1b0e0,args=[1],ecx=m.record,allowed=[(0xa1b0e0,0xa1b3b0)])==0x1040
    case('indexed display cache retains first snapshot')
    m.uc.mem_write(m.record,ctor_bytes)

    for code,mask in ((256,1),(512,2),(1024,0x400),(1280,0x5000),(1536,0x60000)):
        m.uc.mem_write(m.mouse,b'\0'*0x40)
        for off in (0x20,0x24,0x28):m.put(m.mouse+off,mask)
        m.stubs={0x311130:lambda x:x.ret(x.keys),0x2dc790:lambda x:x.ret(x.mouse)}
        m.run(0x812e30,args=[m.output,m.output+1,m.output+2,code],
              allowed=[(0x812e30,0x812ff5)])
        assert bytes(m.uc.mem_read(m.output,3))==b'\1\1\1'
        case('native extended mouse decoder',code=code,mask=mask)
    m.uc.mem_write(m.keys,b'\0'*0x1000)
    for code,flags in ((0,(0,0,0)),(88,(1,0,0)),(67,(0,1,0)),(84,(0,0,1))):
        # Native state bytes: +8 edge, +9 held, +10 released. Decoder out
        # parameters are held, edge, released (813000/813030 return first/second).
        for off,value in zip((8,9,10),flags):m.byte(m.keys+code*8+off,value)
        m.run(0x812e30,args=[m.output,m.output+1,m.output+2,code],
              allowed=[(0x812e30,0x812ff5)])
        expected=bytes((flags[1],flags[0],flags[2]))
        assert bytes(m.uc.mem_read(m.output,3))==expected
        case('native keyboard decoder',code=code,edge_byte8=flags[0],held_byte9=flags[1],released_byte10=flags[2])

    for index,code,want in ((0,0,0xe0b27b),(38,32,0xe0b1e4),(45,0,0xe0b27b)):
        m.put(m.owner+index*8+4,code)
        m.stubs={}
        m.run(0xe0b160,args=[m.output,index],ecx=m.owner,
              allowed=[(0xe0b160,0xe0b2c0)],stops=[0xe0b27b,0xe0b1e4])
        assert m.ended==want
        case('native display key lookup',index=index,code=code,has_key_name=m.ended==0xe0b1e4)

    m.stubs={0x310ab0:lambda x:x.ret(x.manager)}
    for mode in (0,1,2,0xffffffff):
        m.put(m.manager+39*8+8,mode)
        allowed=[(0xe1a7c0,0xe1a830),(0x4ec930,0x4eca10)]
        raw=m.run(0xe1a7c0,allowed=allowed)
        assert raw==mode
        for entry,want,name in ((0x4ec930,mode==0,'default'),(0x4ec9a0,mode==1,'beginner')):
            got=m.run(entry,allowed=allowed)&0xff
            assert got==want,(mode,name,got)
            case('native '+name+' predicate',mode=mode,result=bool(got))

    # The public update uses manager+4 as this for the display/input map. Its
    # original writer stores the key at subobject+index*8+4, hence manager+8.
    m.put(m.frame-0xd8,39)
    m.put(m.frame-0xe0,39)
    m.put(m.frame-0x2f8,m.manager+4)
    m.uc.reg_write(ux.UC_X86_REG_EAX,1)
    m.stubs={}
    m.run(0xe0b575,allowed=[(0xe0b575,0xe0b57a),(0x2a6ca84,0x2a6cadc)],stops=[0x2a6cadc],fragment=True)
    assert m.u32(m.manager+39*8+8)==1
    m.stubs={0x310ab0:lambda x:x.ret(x.manager)}
    assert m.run(0xe1a7c0,allowed=[(0xe1a7c0,0xe1a830)])==1
    case('native map writer feeds mode getter at matching manager offset')

    # Original movement branch, with a controlled low-level keyboard-state
    # singleton. Host camera/world transformation is outside this fragment.
    for keys,want in (((),(0,0)),(('W',),(0,1)),(('S',),(0,-1)),(('A',),(-1,0)),(('D',),(1,0)),
                      (('W','D'),(math.sqrt(.5),math.sqrt(.5))),
                      (('W','S'),(0,-1)),(('A','D'),(1,0))):
        m.uc.mem_write(m.keys,b'\0'*0x1000)
        for key in keys:m.byte(m.keys+ord(key)*8+9,1)
        m.put(m.frame-0x3c,0)
        m.put(m.frame-0x40,m.record)
        m.put(m.frame+8,m.output)
        m.uc.mem_write(m.output,b'\0'*0x20)
        m.stubs={0x311130:lambda x:x.ret(x.keys)}
        m.run(0x81356c,allowed=[(0x81356c,0x8137b1)],stops=[0x8137b1,0x8138e3],fragment=True)
        actual=struct.unpack('<ff',m.uc.mem_read(m.output+0x10,8))
        assert all(abs(a-b)<1e-6 for a,b in zip(actual,want)),(keys,actual,want)
        case('native movement '+(''.join(keys) or 'idle'),vector=actual)
    m.put(m.frame-0x3c,256)
    m.run(0x81356c,allowed=[(0x81356c,0x8137b1)],stops=[0x8137b1,0x8138e3],fragment=True)
    assert m.ended==0x8138e3
    case('nonzero move selector bypasses WASD branch')

    for mode in (0,1,2):
        for shift in (0,1):
            m.put(m.manager+39*8+8,mode)
            m.byte(m.keys+16*8+9,shift)
            m.put(m.frame-0x2e4,m.manager)
            m.put(m.frame-0x38,m.record)
            m.put(m.frame-0x30,m.keys)
            m.byte(m.frame-0x27,0)
            m.stubs={0x310ab0:lambda x:x.ret(x.manager)}
            m.run(0x81452d,allowed=[(0x81452d,0x81458e),(0xe1a7c0,0xe1a830)],stops=[0x81458e],fragment=True)
            got=m.uc.mem_read(m.frame-0x27,1)[0]
            assert got==(mode!=1 or bool(shift)),(mode,shift,got)
            case('native wheel-camera gate',mode=mode,modifier_held=bool(shift),enabled=bool(got))

    # Execute the wheel-selection routine itself. Input query/world services
    # are fixtures; the 3x3 traversal, exclusions and cooldown execute natively.
    for delta,reverse,shift,timer,hole in ((1,0,0,0,None),(-1,0,0,0,None),
                                          (1,1,0,0,None),(1,0,1,0,None),
                                          (1,0,0,1,None),(0,0,0,1,None),
                                          (1,0,0,0,1)):
        m.uc.mem_write(m.owner,b'\0'*0x200)
        m.put(m.output+0x10,0)
        for n in range(9):m.put(m.owner+8+n*4,0 if n==hole else 100+n)
        m.put(m.owner+0x174,1 if delta>0 else 0)
        m.put(m.owner+0x178,1 if delta<0 else 0)
        m.byte(m.owner+0x180,1) # Native routine's enable gate.
        m.f32(m.owner+0x17c,timer)
        m.byte(m.record+0xdc,reverse)
        selected=[]
        def key_query(x):
            assert x.arg(0)==0 and x.arg(1)==42
            x.ret(shift,pop=8)
        def select(x):
            selected.append((x.arg(0),x.arg(1)))
            x.ret(pop=8)
        m.stubs={0x310ab0:lambda x:x.ret(x.manager),0xe19b90:key_query,
                 0xa890c0:lambda x:x.ret(x.misc),0xa1c9a0:lambda x:x.ret(x.record),
                 0xbff5e0:select,0x2efbe0:lambda x:x.ret(x.misc),0x816c80:lambda x:x.ret(0)}
        m.run(0xc00530,args=[m.output,struct.unpack('<I',struct.pack('<f',.125))[0]],ecx=m.owner,
              allowed=[(0xc00530,0xc00800)])
        expected=[] if shift or timer>0 or not delta else [(1,2)] if delta<0 or reverse else [(0,2 if hole==1 else 1)]
        assert selected==expected,(delta,reverse,shift,timer,hole,selected,expected)
        if selected:assert struct.unpack('<f',m.uc.mem_read(m.owner+0x17c,4))[0]==.5
        if not delta and not shift:assert struct.unpack('<f',m.uc.mem_read(m.owner+0x17c,4))[0]==.875
        case('native wheel skill selection',delta=delta,reverse=bool(reverse),modifier_held=bool(shift),
             cooldown=timer,empty_slot=hole,selected=selected)
    m.uc.mem_write(m.record,ctor_bytes)

    # Construct the real native launcher config. The two reset methods copy
    # fresh game defaults after its raw constructor literals. Only base object
    # and destruction/cookie helpers are stubbed; no config file is read.
    def base_ctor(x):
        obj=x.uc.reg_read(ux.UC_X86_REG_ECX)
        x.uc.mem_write(obj,b'\0'*0xf4)
        x.ret(obj)
    m.stubs={0x9e7b50:base_ctor,0x9520:lambda x:x.ret(),0x1092ca0:lambda x:x.ret()}
    m.run(0x7df540,ecx=m.misc,allowed=[(0x7df540,0x7df581),(0x852fb0,0x852fd8),
          (0x852fe0,0x853192),(0x8531a0,0x8531fa),(0xa1c1a0,0xa1c4af),
          (0xa1c080,0xa1c140),(0x85c320,0x85c544)])
    ctor_defaults={r['name']:m.u32(m.misc+12+r['offset']) for r in launcher['key_fields']}
    assert ctor_defaults['SkillA']==67 and ctor_defaults['SkillB']==88 and ctor_defaults['SkillY']==90
    assert ctor_defaults['CameraZoomIn']==1792 and ctor_defaults['CameraZoomOut']==1793
    assert m.u32(m.misc+0xc0)==0 and m.uc.mem_read(m.misc+0xbc,1)[0]==0
    case('native launcher full constructor and reset order',key_fields=40)

    # Launcher reads are stubbed. Execute the real copy instructions, including
    # success/failure and the applied flag. Unknown services cannot execute.
    for available,already in ((False,False),(True,False),(True,True)):
        m.uc.mem_write(m.record,ctor_bytes)
        m.byte(m.record+0xf0,int(already))
        initial=bytes(m.uc.mem_read(m.record,0x100))
        calls=[]
        def init_config(x):
            config=x.uc.reg_read(ux.UC_X86_REG_ECX)
            x.uc.mem_write(config,b'\0'*0xc4)
            x.ret(config)
        def load(x):
            calls.append('load')
            config=x.arg(0)
            for offset in range(0,0xc4,4):x.put(config+offset,0x2000+offset)
            x.byte(config+0xb4,1)
            x.byte(config+0xbc,1)
            x.put(config+0xc0,1)
            x.ret(int(available))
        m.stubs={0x7df540:init_config,0xa1b3b0:load,0x2efbe0:lambda x:x.ret(x.misc),
                 0x818d00:lambda x:x.ret(pop=4)}
        m.run(0xa1bc10,ecx=m.record,allowed=[(0xa1bc10,0xa1c07e)])
        assert bool(m.uc.mem_read(m.record+0xf0,1)[0])
        if already:
            assert calls==[] and bytes(m.uc.mem_read(m.record,0x100))==initial
        elif not available:
            assert bytes(m.uc.mem_read(m.record,0xf0))==initial[:0xf0]
        else:
            for row in launcher['overrides']:
                source=row['source_root_offset']
                want=1 if source in (0xbc,0xc0) else 0x2000+source
                got=int.from_bytes(m.uc.mem_read(m.record+row['target_offset'],row['width']),'little')
                assert got==want,(row,got,want)
            # These two settings aren't copied by this launcher overlay.
            assert m.u32(m.record+0xe4)==16 and m.u32(m.record+0xe8)==32
        case('native launcher overlay',available=available,already_applied=already,load_calls=len(calls))
    report=dict(image_sha256=image.sha256,launcher_constructor_defaults=ctor_defaults,
                tool_sha256=hashlib.sha256(__file__.encode()).hexdigest(),
                passed=True,cases=cases,case_count=len(cases),
                limitations=['Original routines executed in Unicorn with explicit singleton/config stubs.',
                             'No real client/OS/DLL/network execution; no live binding or UI fidelity claim.'])
    report['tool_sha256']=hashlib.sha256((recover.HERE/'native_checks.py').read_bytes()).hexdigest()
    (recover.HERE/'output/native_execution.json').write_text(json.dumps(report,indent=2)+'\n','utf-8')
    print(f'{len(cases)}/{len(cases)} bounded original-x86 checks PASS')

if __name__=='__main__':main()
