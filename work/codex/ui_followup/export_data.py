"""Export exact read-only task inputs into this task's private directory."""
import hashlib
import json
from pathlib import Path
import sys
import recover
sys.path.insert(0,str(recover.ROOT))
sys.path.insert(0,str(recover.ROOT/'work/claude'))
import bfbr_decode
import bres

def main():
    out=recover.HERE/'output/data';out.mkdir(exist_ok=True)
    rows=[]
    for relative in ('Data/json/player/SkillObtainingPattern.json','Data/json/player/PlayerSkillParam.json',
                     'Data/campaign/default/titles.bres','Data/campaign/default/cam_TUTORIAL_01.bres'):
        source=recover.ROOT/relative;raw=source.read_bytes();clear=bfbr_decode.decode_bfbr(raw)
        dest=out/source.name;dest.write_bytes(clear)
        row=dict(source=relative,source_sha256=hashlib.sha256(raw).hexdigest(),decoded_sha256=hashlib.sha256(clear).hexdigest(),size=len(clear),members=[])
        if source.suffix=='.bres':
            for n,cmd,size,f,payload in bres.files(bres.parse(clear)):
                if not n:continue
                assert Path(n).name==n
                # BRES category prefixes contain colons. They are archive names,
                # not Windows ADS paths. Preserve the archive name in the manifest.
                child=out/source.stem/n.replace(':','__');child.parent.mkdir(exist_ok=True)
                child.write_bytes(payload[:size]);row['members'].append(dict(name=n,export=child.name,size=size,sha256=hashlib.sha256(payload[:size]).hexdigest()))
                if 'TUTORIAL' in source.name or 'TUTORIAL' in n:print(source.name,n,'->',child.name,size)
        rows.append(row)
    (out/'manifest.json').write_text(json.dumps(rows,indent=2)+'\n','utf-8')

if __name__=='__main__':main()
