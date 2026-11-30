"""Candidate operands using the native control mode field offset."""
import json
import recover
from recover import resolver
im=resolver.Image()
rows={}
for s in im.code:
    raw=im.read(s.VirtualAddress,s.SizeOfRawData)
    pos=0
    while (pos:=raw.find(b'\xd8\x00\x00\x00',pos)) >= 0:
        at=s.VirtualAddress+pos
        for back in range(1,6):
            rva=at-back
            ins=im.instruction(rva)
            if ins and ins.mnemonic in ('mov','cmp','lea') and any(o.type==resolver.cs.CS_OP_MEM and o.mem.disp==0xd8 and o.mem.base for o in ins.operands):
                rows[rva]=dict(rva=rva,instruction=ins.mnemonic+' '+ins.op_str)
        pos+=1
(recover.HERE/'output/mode_candidates.json').write_text(json.dumps(list(rows.values()),indent=2)+'\n','utf-8')
for r in sorted(rows.values(),key=lambda x:x['rva']):
    if 0x800000<=r['rva']<0xe20000:
        print(hex(r['rva']),r['instruction'])
