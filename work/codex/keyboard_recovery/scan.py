"""Candidate search only; callers must confirm paths and object identity."""
import json
import struct
import recover
from recover import resolver

image = resolver.Image()
rows = {}
# Search immediate values expected in keyboard constructors, then disassemble
# backward candidates. Operand checks exclude raw coincidences but cannot prove
# that a start address is reachable or a memory base is a keyboard object.
values = (0x58, 0x43, 0x54, 0x57, 0x41, 0x53, 0x44, 0x700, 0x701)
for s in image.code:
    raw = image.read(s.VirtualAddress,s.SizeOfRawData)
    for value in values:
        needle=struct.pack('<I',value)
        pos=0
        while (pos:=raw.find(needle,pos)) >= 0:
            at=s.VirtualAddress+pos
            for back in range(1,12):
                rva=at-back
                ins=image.instruction(rva)
                if not ins or ins.mnemonic != 'mov' or len(ins.operands)!=2:
                    continue
                dst,src=ins.operands
                if dst.type==resolver.cs.CS_OP_MEM and src.type==resolver.cs.CS_OP_IMM and src.imm==value and 0x3c<=dst.mem.disp<=0xf0 and dst.mem.base:
                    rows[rva]=dict(rva=rva, instruction=ins.mnemonic+' '+ins.op_str,disp=dst.mem.disp,value=value)
            pos+=1
out=recover.HERE/'output/constructor_candidates.json'
out.write_text(json.dumps(list(rows.values()),indent=2)+'\n','utf-8')
for row in sorted(rows.values(),key=lambda x:x['rva']):
    print(hex(row['rva']),row['instruction'])
