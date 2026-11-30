"""Read-only, hash-gated PC 1.70 keyboard evidence extraction."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / 'work/codex/ui_controller'))
import ui_xrefs
from followup_analyzer import linear_dump, incoming_edges

resolver = ui_xrefs.resolver

def main():
    p = argparse.ArgumentParser(__doc__)
    p.add_argument('--strings', nargs='*')
    p.add_argument('--wide', nargs='*')
    p.add_argument('--target', action='append', default=[])
    p.add_argument('--linear', action='append', default=[])
    p.add_argument('--trace', action='append', default=[])
    p.add_argument('--callers', action='append', default=[])
    p.add_argument('--pool', action='append', default=[])
    p.add_argument('--u32', action='append', default=[])
    p.add_argument('--limit', type=int, default=2500)
    args = p.parse_args()
    image = resolver.Image()
    out = HERE / 'output'
    out.mkdir(exist_ok=True)
    provenance = dict(image_sha256=image.sha256, image_base=image.base,
                      tool_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
    wide_rows=[]
    for name in args.wide or []:
        needle=name.encode('utf-16le')+b'\0\0'
        offset=0
        locations=[]
        while (offset:=image.data.find(needle,offset)) >= 0:
            rva=ui_xrefs.file_offset_to_rva(image,offset)
            if rva is not None:
                locations.append(dict(rva=rva,xrefs=ui_xrefs.confirmed_xrefs(image,rva)))
            offset+=1
        wide_rows.append(dict(name=name,locations=locations))
    if args.wide is not None:
        (out/'wide_strings.json').write_text(json.dumps(dict(**provenance,strings=wide_rows),indent=2)+'\n','utf-8')
        for row in wide_rows:print('wide',row['name'],row['locations'])
    for spec in args.u32:
        rva, size = (int(x,0) for x in spec.split(':'))
        for off in range(0,size,4):
            n=struct.unpack('<I',image.read(rva+off,4))[0]
            value=''
            try:
                value=image.read(n-image.base,80).split(b'\0')[0].decode('ascii')
                if not all(32<=ord(c)<127 for c in value): value=''
            except (ValueError,UnicodeDecodeError): pass
            print(hex(rva+off),hex(n),repr(value))
    for value in args.callers:
        rva = int(value, 0)
        row = dict(rva=rva, incoming=incoming_edges(image, rva), pointers=ui_xrefs.raw_pointer_locations(image,rva))
        (out / f'callers_{rva:x}.json').write_text(json.dumps(row,indent=2)+'\n','utf-8')
        print(json.dumps(row))
    for spec in args.pool:
        rva, size = (int(x,0) for x in spec.split(':'))
        for m in re.finditer(rb'[ -~]{2,}\x00',image.read(rva,size)):
            print(hex(rva+m.start()),repr(m.group()[:-1].decode('ascii')))
    if args.strings is not None or args.target:
        rows = []
        for name in args.strings or []:
            locations = []
            for rva in ui_xrefs.string_locations(image, name):
                locations.append(dict(rva=rva, xrefs=ui_xrefs.confirmed_xrefs(image, rva),
                                      pointers=ui_xrefs.raw_pointer_locations(image, rva)))
            rows.append(dict(name=name, locations=locations))
        targets = [dict(rva=int(x, 0), xrefs=ui_xrefs.confirmed_xrefs(image, int(x, 0)))
                   for x in args.target]
        (out / 'xrefs.json').write_text(json.dumps(dict(**provenance, strings=rows, targets=targets), indent=2)+'\n', 'utf-8')
        for row in rows:
            print(row['name'], [(hex(x['rva']), [hex(y['rva']) for y in x['xrefs']]) for x in row['locations']])
        for target in targets:
            print('target', hex(target['rva']), [(hex(x['rva']), x['instruction']) for x in target['xrefs']])
    for kind in ('linear', 'trace'):
        for spec in getattr(args, kind):
            label, value = spec.split('=', 1)
            if not re.fullmatch('[a-z0-9_]+', label):
                raise ValueError('Invalid output label')
            if kind == 'linear':
                rva, size = (int(x, 0) for x in value.split(':'))
                (out / (label+'.asm')).write_text(linear_dump(image, rva, size), 'utf-8')
            else:
                report = dict(**provenance, traces=[resolver.walk(image, int(value, 0), args.limit, cfg=True)])
                (out / (label+'.json')).write_text(json.dumps(report, indent=2)+'\n', 'utf-8')
                (out / (label+'.asm')).write_text(resolver.render(report), 'utf-8')
                print(label, report['traces'][0]['instruction_count'], 'instructions')

if __name__ == '__main__':
    main()
