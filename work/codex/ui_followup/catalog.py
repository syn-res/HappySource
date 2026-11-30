"""Find native ASCII/UTF16 identifiers and independently export selected movies."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import zlib
import recover

def main():
    p=argparse.ArgumentParser(__doc__)
    p.add_argument('--native',nargs='*')
    p.add_argument('--movies',nargs='*')
    p.add_argument('--label',default='catalog')
    args=p.parse_args();out=recover.HERE/'output';out.mkdir(exist_ok=True)
    if args.native:
        image=recover.resolver.Image();found=[]
        patterns=[re.compile(x,re.I) for x in args.native]
        for section in image.sections:
            start=section.VirtualAddress;raw=image.read(start,section.SizeOfRawData)
            for encoding,pattern in (('ascii',rb'[ -~]{4,}\x00'),('utf-16-le',rb'(?:[ -~]\x00){4,}\x00\x00')):
                for m in re.finditer(pattern,raw):
                    value=m.group().decode(encoding).rstrip('\0')
                    if len(value)<250 and any(x.search(value) for x in patterns):
                        rva=start+m.start();found.append(dict(rva=rva,encoding=encoding,value=value))
        (out/(args.label+'.json')).write_text(json.dumps(dict(image_sha256=image.sha256,strings=found),indent=2)+'\n','utf-8')
        for row in found:print(hex(row['rva']),row['encoding'],row['value'])
    if args.movies is not None:
        sys.path.insert(0,str(recover.ROOT));sys.path.insert(0,str(recover.ROOT/'work/claude'))
        sys.path.insert(0,str(recover.ROOT/'work/claude/goal'))
        sys.path.insert(0,str(recover.ROOT/'work/codex/hud_recovery'))
        import bfbr_decode,bres,as2_dis,movie_graph
        rows=[]
        for source in sorted((recover.ROOT/'Data/scaleform').glob('*.bres')):
            raw=source.read_bytes();clear=bfbr_decode.decode_bfbr(raw)
            for name,cmd,size,f,payload in bres.files(bres.parse(clear)):
                if not name or not name.lower().endswith('.sgfx'):continue
                row=dict(archive=source.stem,movie=name,source_sha256=hashlib.sha256(raw).hexdigest(),
                         payload_sha256=hashlib.sha256(payload[:size]).hexdigest(),size=size)
                rows.append(row)
                if not args.movies or not any(re.search(x,source.stem+'/'+name,re.I) for x in args.movies):continue
                dest=out/'movies'/source.stem/name;dest.parent.mkdir(parents=True,exist_ok=True)
                assert Path(name).name==name
                dest.write_bytes(payload[:size]);movie=as2_dis.movie(dest)
                lines=[]
                for i,block in enumerate(as2_dis.action_blocks(movie)):
                    lines.append(f'== block {i}');as2_dis.disasm(block,0,len(block),[],'',lines,None)
                dest.with_suffix('.as2.txt').write_text('\n'.join(lines)+'\n','utf-8')
                graph=movie_graph.graph(movie)
                dest.with_suffix('.graph.json').write_text(json.dumps(graph,indent=2)+'\n','utf-8')
                print('EXPORTED',source.stem,name,size)
        (out/'movie_inventory.json').write_text(json.dumps(rows,indent=2)+'\n','utf-8')
        print('ALL MOVIES',[(x['archive'],x['movie']) for x in rows])

if __name__=='__main__':main()
