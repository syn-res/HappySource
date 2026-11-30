"""Read-only hash-gated HUD native evidence tools for PC 1.70."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
sys.path.insert(0,str(ROOT/'work/codex/ui_controller'))
import ui_xrefs
from followup_analyzer import linear_dump,incoming_edges
resolver=ui_xrefs.resolver

def cstring(image,rva,limit=256):
    return image.read(rva,limit).split(b'\0')[0].decode('ascii')

def main():
    p=argparse.ArgumentParser(__doc__)
    p.add_argument('--strings',nargs='*')
    p.add_argument('--catalog',action='store_true')
    p.add_argument('--linear',action='append',default=[])
    p.add_argument('--trace',action='append',default=[])
    p.add_argument('--chain',action='append',default=[])
    p.add_argument('--callers',action='append',default=[])
    p.add_argument('--pool',action='append',default=[])
    p.add_argument('--target',action='append',default=[])
    p.add_argument('--u32',action='append',default=[])
    p.add_argument('--heads',action='append',default=[])
    p.add_argument('--store-pairs',action='store_true')
    p.add_argument('--field-stores',action='append',default=[])
    p.add_argument('--limit',type=int,default=3500)
    p.add_argument('--label',default='xrefs')
    args=p.parse_args()
    image=resolver.Image()
    out=HERE/'output'
    out.mkdir(exist_ok=True)
    provenance=dict(image_sha256=image.sha256,image_base=image.base,
                    tool_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
    if args.catalog:
        rows=[]
        for m in re.finditer(rb'[A-Za-z_$#][A-Za-z0-9_.%$# /:\\<>\-=\'{}]*\x00',image.read(0x13e3c98,0x1a00)):
            name=m.group()[:-1].decode('ascii')
            rva=0x13e3c98+m.start()
            rows.append(dict(name=name,rva=rva,xrefs=ui_xrefs.confirmed_xrefs(image,rva)))
        (out/'hud_catalog.json').write_text(json.dumps(dict(**provenance,strings=rows),indent=2)+'\n','utf-8')
        for row in rows:
            if row['xrefs']:print(row['name'],[(hex(x['rva']),x['instruction']) for x in row['xrefs']])
    if args.strings is not None or args.target:
        rows=[]
        for name in args.strings or []:
            locations=[dict(rva=rva,xrefs=ui_xrefs.confirmed_xrefs(image,rva),
                            pointers=ui_xrefs.raw_pointer_locations(image,rva))
                       for rva in ui_xrefs.string_locations(image,name)]
            rows.append(dict(name=name,locations=locations))
            print(name,[(hex(r['rva']),[hex(x['rva']) for x in r['xrefs']]) for r in locations])
        targets=[dict(rva=int(x,0),xrefs=ui_xrefs.confirmed_xrefs(image,int(x,0))) for x in args.target]
        assert re.fullmatch('[a-z0-9_]+',args.label)
        (out/(args.label+'.json')).write_text(json.dumps(dict(**provenance,strings=rows,targets=targets),indent=2)+'\n','utf-8')
        for row in targets:print('target',hex(row['rva']),row['xrefs'])
    for spec in args.pool:
        rva,size=(int(x,0) for x in spec.split(':'))
        for m in re.finditer(rb'[ -~]{2,}\x00',image.read(rva,size)):
            print(hex(rva+m.start()),repr(m.group()[:-1].decode('ascii')))
    for spec in args.u32:
        rva,size=(int(x,0) for x in spec.split(':'))
        for off in range(0,size,4):
            value=struct.unpack('<I',image.read(rva+off,4))[0]
            try:s=cstring(image,value-image.base,100)
            except (ValueError,UnicodeDecodeError):s=''
            print(hex(rva+off),hex(value),repr(s) if s.isprintable() else '')
    for spec in args.heads:
        rva,size=(int(x,0) for x in spec.split(':'))
        raw=image.read(rva,size)
        print('Candidate prologues (not proof of a function):',
              [hex(rva+m.start()) for m in re.finditer(rb'\x55\x8b\xec',raw)])
    if args.store_pairs:
        # Candidates only: byte matching can overlap instructions. Confirm each
        # from a valid function entry before assigning any semantic meaning.
        for section in image.code:
            start=section.VirtualAddress;raw=image.read(start,section.SizeOfRawData)
            for m in re.finditer(rb'\xf3\x0f\x11[\x40-\x7f]\x20',raw):
                window=raw[m.start():m.start()+320]
                if re.search(rb'\xf3\x0f\x11[\x40-\x7f]\x24',window):print(hex(start+m.start()))
    for field in args.field_stores:
        offset=int(field,0)
        for section in image.code:
            start=section.VirtualAddress;raw=image.read(start,section.SizeOfRawData)
            for m in re.finditer(rb'(?:\xf3\x0f\x11[\x80-\xbf]|\xd9[\x98-\x9f]|\x89[\x80-\xbf])'+re.escape(struct.pack('<I',offset)),raw):
                print('candidate float store',hex(start+m.start()))
    for value in args.callers:
        rva=int(value,0)
        row=dict(**provenance,rva=rva,incoming=incoming_edges(image,rva),
                 pointers=ui_xrefs.raw_pointer_locations(image,rva))
        (out/f'callers_{rva:x}.json').write_text(json.dumps(row,indent=2)+'\n','utf-8')
        print(json.dumps(row))
    for spec in args.chain:
        label,span=spec.split('=',1);lo,hi=(int(x,0) for x in span.split(':'))
        assert re.fullmatch('[a-z0-9_]+',label)
        todo=[lo];seen=set();traces=[]
        while todo:
            entry=todo.pop(0)
            if entry in seen:continue
            seen.add(entry);trace=resolver.walk(image,entry,args.limit,cfg=True);traces.append(trace)
            for ins in trace['instructions']:
                if ins['mnemonic']=='push' and re.fullmatch('0x[0-9a-f]+',ins['operands']):
                    dest=int(ins['operands'],16)-image.base
                    if lo<=dest<hi and dest not in seen:todo.append(dest)
        report=dict(**provenance,traces=traces,continuation_range=[lo,hi],
                    note='Candidate push continuations only; a CFG is not a behavior proof.')
        (out/(label+'.json')).write_text(json.dumps(report,indent=2)+'\n','utf-8')
        (out/(label+'.asm')).write_text(resolver.render(report),'utf-8')
        print(label,'continuations',','.join(hex(x) for x in sorted(seen)))
    for kind in ('trace','linear'):
        for spec in getattr(args,kind):
            label,value=spec.split('=',1)
            assert re.fullmatch('[a-z0-9_]+',label)
            if kind=='linear':
                rva,size=(int(x,0) for x in value.split(':'))
                (out/(label+'.asm')).write_text(linear_dump(image,rva,size),'utf-8')
            else:
                trace=resolver.walk(image,int(value,0),args.limit,cfg=True)
                report=dict(**provenance,traces=[trace])
                (out/(label+'.json')).write_text(json.dumps(report,indent=2)+'\n','utf-8')
                (out/(label+'.asm')).write_text(resolver.render(report),'utf-8')
                print(label,trace['instruction_count'],'instructions')

if __name__=='__main__':main()
