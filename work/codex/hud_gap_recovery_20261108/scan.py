"""Candidate byte/string scans, not proof of reachable instruction semantics."""
import argparse
import json
import re
import struct
import recover

p=argparse.ArgumentParser()
p.add_argument('--strings')
p.add_argument('--stores',nargs='*')
p.add_argument('--pairs',nargs=4,metavar=('START','END','FIELD_A','FIELD_B'))
p.add_argument('--label',default='scan')
a=p.parse_args()
im=recover.resolver.Image()
rows=[]
if a.strings:
    pat=re.compile(a.strings,re.I)
    for s in im.pe.sections:
        start=s.VirtualAddress
        for m in re.finditer(rb'[ -~]{4,}\x00',im.read(start,s.SizeOfRawData)):
            name=m.group()[:-1].decode('ascii')
            if pat.search(name):rows.append(dict(rva=start+m.start(),name=name))
if a.stores:
    for field in a.stores:
        off=int(field,0)
        for s in im.code:
            start=s.VirtualAddress
            pat=rb'(?:\xf3\x0f\x11[\x80-\xbf]|\xd9[\x98-\x9f]|\x89[\x80-\xbf]|\xc7[\x80-\x87])'+re.escape(struct.pack('<I',off))
            for m in re.finditer(pat,im.read(start,s.SizeOfRawData)):
                rows.append(dict(field=off,rva=start+m.start()))
if a.pairs:
    start,end,field_a,field_b=(int(value,0) for value in a.pairs)
    data=im.read(start,end-start)
    needle_b=struct.pack('<I',field_b)
    for match in re.finditer(re.escape(struct.pack('<I',field_a)),data):
        offset=match.start()
        nearby=data.find(needle_b,max(0,offset-100),offset+100)
        if nearby>=0:
            rows.append(dict(rva=start+offset,other_rva=start+nearby,field=field_a))
out=recover.HERE/'output'
out.mkdir(exist_ok=True)
(out/(a.label+'.json')).write_text(json.dumps(dict(image_sha256=im.sha256,rows=rows),indent=2)+'\n','utf-8')
for row in rows:print({k:hex(v) if k in ('rva','other_rva','field') else v for k,v in row.items()})
