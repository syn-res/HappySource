"""Read-only native field candidates and raw constant inspection."""
import argparse
import json
import struct
import sys
import recover

def main():
    sys.stdout.reconfigure(encoding='utf-8')
    p=argparse.ArgumentParser(__doc__)
    p.add_argument('--field',action='append',default=[])
    p.add_argument('--constant',action='append',default=[])
    args=p.parse_args();im=recover.resolver.Image();rows=[]
    for value in args.field:
        field=int(value,0);found={}
        for section in im.code:
            start=section.VirtualAddress;raw=im.read(start,section.SizeOfRawData)
            at=raw.find(struct.pack('<I',field))
            while at>=0:
                for back in range(1,8):
                    rva=start+at-back
                    if rva<start:continue
                    ins=im.instruction(rva)
                    if not ins or ins.size<back+4:continue
                    for operand in ins.operands:
                        if operand.type==recover.resolver.cs.CS_OP_IMM and operand.imm==field:
                            found[rva]=recover.resolver.item(im,ins)
                        if (operand.type==recover.resolver.cs.CS_OP_MEM and operand.mem.disp==field
                            and operand.mem.base not in (recover.resolver.x86.X86_REG_ESP,recover.resolver.x86.X86_REG_EBP)):
                            found[rva]=recover.resolver.item(im,ins)
                at=raw.find(struct.pack('<I',field),at+1)
        entries=sorted(found.values(),key=lambda x:x['rva'])
        rows.append(dict(field=field,candidates=entries))
        print('FIELD CANDIDATES',hex(field))
        for row in entries:print(hex(row['rva']),row['mnemonic'],row['operands'])
    for value in args.constant:
        rva=int(value,0);raw=im.read(rva,96)
        wide=raw[:next((i for i in range(0,94,2) if raw[i:i+2]==b'\0\0'),94)].decode('utf-16-le',errors='replace')
        row=dict(rva=rva,hex=raw[:16].hex(),f32=struct.unpack('<f',raw[:4])[0],
                 f64=struct.unpack('<d',raw[:8])[0],utf16=wide)
        print(row)
    if rows:(recover.HERE/'output/field_candidates.json').write_text(json.dumps(dict(image_sha256=im.sha256,rows=rows),indent=2)+'\n','utf-8')

if __name__=='__main__':main()
