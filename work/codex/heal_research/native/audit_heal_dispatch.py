"""Reproduce the cleric-skill -> full-HP native dispatch proof, read-only.

All addresses in output are RVAs in the SHA-gated recovered analysis image.
This extracts static instructions/data; it does not execute the client.
"""
from pathlib import Path
from contextlib import redirect_stdout
import hashlib, io, json, struct
import probe

HERE=Path(__file__).resolve().parent
EXPECTED='67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa'
sha=hashlib.sha256(probe.data).hexdigest()
assert sha==EXPECTED,(sha,EXPECTED)
assert probe.BASE==0x10000000

def get(rva,n):return probe.data[probe.rva_off(rva):probe.rva_off(rva)+n]
def check(rva,expected):
    actual=get(rva,len(expected))
    assert actual==expected,(hex(rva),actual.hex(),expected.hex())
    return dict(rva=hex(rva),bytes=actual.hex())

checks=[]
# Exact enum registration ties value 31 to the named cleric healing skill.
checks.append(check(0xa5a387,b'\x6a\x1f\x68\x10\xc2\x3d\x11'))
assert get(0x13dc210,len(b'SKILL_C_HEALING\0'))==b'SKILL_C_HEALING\0'
# Dispatcher sign-extends byte 1 of a packed skill message at this+0x28.
checks.append(check(0x2b3a7f,b'\x8b\x48\x28\xc1\xe1\x10\xc1\xf9\x18'))
skill=0x1f
index=skill-6
selector=get(0x2b507c+index,1)[0]
destination=struct.unpack('<I',get(0x2b500c+selector*4,4))[0]-probe.BASE
assert selector==8 and destination==0x2b3c42,(selector,hex(destination))
checks.append(check(0x2b3c42,bytes.fromhex('8b4510508b4d0c518b8d60fbffffe82bf7ffff')))
# Wrapper passes float 0.0 as fourth cdecl argument before calling apply helper.
checks.append(check(0x2b3388,bytes.fromhex('f30f1005c4bd3911f30f110424')))
assert struct.unpack('<f',get(0x139bdc4,4))[0]==0
checks.append(check(0x2b33aa,bytes.fromhex('e881400000')))

report=dict(analysis_image_sha256=sha,image_base=hex(probe.BASE),
    kind='Static native dispatch proof; bounded helper emulation is a separate report.',
    confirmed=dict(skill_name='SKILL_C_HEALING',skill_value=skill,
        packed_skill_field='signed byte 1 of dword at this+0x28',
        dispatcher_rva='0x2B3A30',selector_table_rva='0x2B507C',
        destination_table_rva='0x2B500C',table_index=index,selector=selector,
        case_rva=hex(destination),wrapper_rva='0x2B3380',
        apply_rva='0x2B7430',requested_amount=0,
        result='For a living recipient below its effective maximum HP, amount zero fills to that maximum.'),
    limitations=[
        'The complete cast -> message construction -> delivery chain is not traced here.',
        'This does not establish target eligibility, self-heal policy, range/line-of-sight, interruptions or network delivery.',
        'Effective maximum HP helper 0x6942E0 includes job/buff rules; do not substitute a fixed class HP.',
        'Zero-amount effect dispatch rejects full HP, whereas a positive amount can return true at full HP.'
    ],checks=checks)
(HERE/'heal_dispatch_proof.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
trace=io.StringIO()
with redirect_stdout(trace):
    print(f'Analysis SHA256: {sha}\nAll addresses are RVAs, base {probe.BASE:#x}.')
    for name,start,count in [
        ('Skill enum registration',0xa5a380,9),
        ('Recipient-side skill dispatch',0x2b3a79,15),
        ('Healing case',0x2b3c42,7),
        ('Amount-zero wrapper',0x2b3380,21),
        ('HP application helper',0x2b7430,65),
        ('Job HpMax and buff contribution in effective maximum getter',0x694308,24),
        ('Area-helper request/geometry',0x62ae4b,24),
        ('Area-helper eligibility/team and apply call',0x62b0d3,67),
    ]:
        print(f'\n## {name}')
        probe.dis(start,count)
(HERE/'heal_native_trace.asm').write_text(trace.getvalue(),encoding='utf-8')
print(f'PASS: skill {skill} -> selector {selector} -> {destination:#x} -> zero amount -> 0x2B7430.')
