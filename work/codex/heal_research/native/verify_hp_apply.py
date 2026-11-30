"""Bounded emulation of recovered HP application function RVA 0x2B7430.

Executes only this function and five explicit in-memory helper stubs. It does
not start HappyWars.exe, load game DLLs, or change the recovered image on disk.
Max-HP/effect helpers are stubbed, so this verifies the local amount/clamp
arithmetic, not how a live cleric selects targets or constructs the message.
"""
from pathlib import Path
import hashlib, json, struct, sys

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[3]
UNPACK=ROOT/'work/codex/unpack'
sys.path.insert(0,str(UNPACK/'deps'))
sys.path.insert(0,str(UNPACK/'static/deps'))
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_ESP, UC_X86_REG_EIP, UC_X86_REG_EAX, UC_X86_REG_ECX

IMAGE=UNPACK/'HappyWars.analysis.pe'
EXPECTED='67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa'
blob=IMAGE.read_bytes()
actual=hashlib.sha256(blob).hexdigest()
if actual!=EXPECTED:
    raise SystemExit(f'Unexpected analysis image SHA-256: {actual}')
pe=pefile.PE(data=blob,fast_load=True)
base=pe.OPTIONAL_HEADER.ImageBase
uc=Uc(UC_ARCH_X86,UC_MODE_32)
uc.mem_map(base,(pe.OPTIONAL_HEADER.SizeOfImage+0xfff)&~0xfff)
uc.mem_write(base,pe.get_memory_mapped_image())
region=0x50000000
uc.mem_map(region,0x10000)
stop=region+0x100
maxhp_address=region+0x200
recipient=region+0x1000
effect_object=region+0x2000
stack=region+0xf000

# Stubs return a caller-specified float max HP, dummy effect/name handles, and
# preserve the calling conventions of the five original helpers.
stubs={
    base+0x6942e0: b'\xd9\x05'+struct.pack('<I',maxhp_address)+b'\xc3',
    base+0x2b7b20: b'\xb8'+struct.pack('<I',effect_object)+b'\xc3',
    base+0x005f50: b'\xc3',
    base+0x006f80: b'\xb8\x01\x00\x00\x00\xc3',
    base+0x66f170: b'\xc2\x04\x00',
}
for address,code in stubs.items():uc.mem_write(address,code)
state={'effects':0,'stopped':False,'instructions':0}

def hook(machine,address,size,user):
    state['instructions']+=1
    if address==stop:
        state['stopped']=True
        machine.emu_stop()
        return
    if address==base+0x66f170:state['effects']+=1
    if base+0x2b7430<=address<=base+0x2b7521:return
    if base+0x2b3380<=address<=base+0x2b33b5:return
    if any(start<=address<start+len(code) for start,code in stubs.items()):return
    raise RuntimeError(f'Unexpected control transfer to {address:#x}')

uc.hook_add(UC_HOOK_CODE,hook)
cases=[
    ('ordinary_zero_means_full',20,80,0,80,True),
    ('negative_means_full',20,80,-1,80,True),
    ('positive_partial',20,80,15,35,True),
    ('positive_clamps_at_max',70,80,50,80,True),
    ('dead_zero_rejected',0,80,0,0,False),
    ('dead_positive_rejected',0,80,50,0,False),
    ('negative_hp_rejected',-5,80,50,-5,False),
    ('already_full_zero_rejected',80,80,0,80,False),
    ('already_full_positive_still_effect',80,80,5,80,True),
    ('fractional_hp_preserved',20.25,80.5,5.25,25.5,True),
    ('actual_wrapper_fills_to_max',20,80,0,80,True,'wrapper'),
    ('actual_wrapper_dead_rejected',0,80,0,0,False,'wrapper'),
    ('actual_wrapper_full_rejected',80,80,0,80,False,'wrapper'),
]
results=[]
for case in cases:
    name,hp,maxhp,amount,want_hp,want_success=case[:6]
    wrapper=len(case)>6
    state.update(effects=0,stopped=False,instructions=0)
    uc.mem_write(recipient,b'\0'*0x100)
    uc.mem_write(recipient+0x48,struct.pack('<f',hp))
    uc.mem_write(maxhp_address,struct.pack('<f',maxhp))
    # Wrapper is thiscall(context, body); helper is cdecl(context, body, source ID, amount).
    if wrapper:
        uc.mem_write(stack,struct.pack('<III',stop,recipient,recipient))
        uc.reg_write(UC_X86_REG_ECX,recipient)
    else:
        uc.mem_write(stack,struct.pack('<IIII',stop,recipient,recipient,0)+struct.pack('<f',amount))
    uc.reg_write(UC_X86_REG_ESP,stack)
    entry=0x2b3380 if wrapper else 0x2b7430
    uc.emu_start(base+entry,0,count=2000)
    got_hp=struct.unpack('<f',uc.mem_read(recipient+0x48,4))[0]
    success=bool(uc.reg_read(UC_X86_REG_EAX)&0xff)
    assert state['stopped'],f'{name}: did not return'
    assert got_hp==want_hp,(name,got_hp,want_hp)
    assert success==want_success,(name,success,want_success)
    assert state['effects']==int(want_success),(name,state)
    results.append(dict(name=name,entry_rva=hex(entry),initial_hp=hp,max_hp=maxhp,requested_amount=amount,
                        result_hp=got_hp,success=success,effect_calls=state['effects'],
                        instructions=state['instructions'],passed=True))

report=dict(analysis_image_sha256=actual,image_base=hex(base),function_rva='0x2B7430',wrapper_rva='0x2B3380',
    method='Unicorn 2.1.4 bounded recovered-x86 execution with five explicit in-memory helper stubs',
    limitations=['Does not prove the cleric cast-to-message bridge or target selection.',
                 'Max HP and effect lookup/emission helpers are stubs; original HP arithmetic executes.',
                 'Does not execute original client startup, DLLs, networking or gameplay loop.'],
    tests=results,passed=len(results),failed=0)
(HERE/'hp_apply_emulation.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print(f'PASS: {len(results)} recovered-x86 HP application scenarios; original files unchanged.')
