"""Read-only gameplay/action/script extraction for parameter research."""
from pathlib import Path
import hashlib,json,re,sys

OUT=Path(__file__).resolve().parent
ROOT=OUT.parents[3]
sys.path[:0]=[str(ROOT),str(ROOT/'work/claude')]
from bfbr_decode import decode_bfbr,strip_json_comments
import bres

manifest=[]
texts={}
parsed={}

def save(key,data,source_hash):
    try:
        text=data.decode('utf-8-sig'); encoding='utf-8-sig'
    except UnicodeDecodeError:
        text=data.decode('cp932'); encoding='cp932'
    clean=text.replace('\r\n','\n').replace('\r','')
    rel=key.replace('#','/embedded/').replace(':','%3A')
    path=OUT/'sources'/rel
    path.parent.mkdir(parents=True,exist_ok=True)
    Path(str(path)+'.raw').write_bytes(data)
    Path(str(path)+'.txt').write_text(clean,encoding='utf-8',newline='\n')
    entry={'source':key,'source_encrypted_sha256':source_hash,
           'payload_sha256':hashlib.sha256(data).hexdigest(),'payload_bytes':len(data),
           'encoding':encoding,'utf8_view':Path(str(path)+'.txt').relative_to(ROOT).as_posix()}
    if key.lower().endswith('.json'):
        try:
            obj=json.loads(strip_json_comments(text));parsed[key]=obj
            Path(str(path)+'.parsed.json').write_text(json.dumps(obj,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
        except ValueError as e: entry['json_error']=str(e)
    manifest.append(entry);texts[key]=clean

for p in sorted((ROOT/'Data/json/action').glob('*.json')):
    raw=p.read_bytes();save(p.relative_to(ROOT).as_posix(),decode_bfbr(raw,recover_adler=True),hashlib.sha256(raw).hexdigest())
for p in sorted((ROOT/'Data').rglob('*.nut')):
    raw=p.read_bytes();save(p.relative_to(ROOT).as_posix(),decode_bfbr(raw,recover_adler=True),hashlib.sha256(raw).hexdigest())
for p in sorted(list((ROOT/'Data/campaign').rglob('*.bres'))+list((ROOT/'Data/stage/mini').glob('*.bres'))):
    raw=p.read_bytes();clear=decode_bfbr(raw,recover_adler=True)
    for name,cmd,size,ch,fb in bres.files(bres.parse(clear)):
        if name and (name.lower().endswith('.nut') or name in ['StageSetTable.json','StageCameraParam.json']):
            save(p.relative_to(ROOT).as_posix()+'#'+name,fb[:size],hashlib.sha256(raw).hexdigest())

pattern=re.compile(r'grav|jump|speed|accel|decel|friction|spawn|respawn|startpos|start_pos|frame|delta|move',re.I)
hits=[]
for key,text in texts.items():
    for i,line in enumerate(text.splitlines(),1):
        if pattern.search(line): hits.append({'source':key,'line':i,'text':line.strip()})
(OUT/'manifest.json').write_text(json.dumps(manifest,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
(OUT/'keyword_hits.json').write_text(json.dumps(hits,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
summaries={}
for key,obj in parsed.items():
    if '/action/' in key:
        summaries[key]={'states':list(obj),'commands':sorted({c.get('@class','') for v in obj.values() if isinstance(v,list) for c in v if isinstance(c,dict)})}
(OUT/'action_summary.json').write_text(json.dumps(summaries,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
print(json.dumps({'sources':len(manifest),'scripts':sum(k.endswith('.nut') for k in texts),'keyword_hits':len(hits),'actions':len(summaries),'parse_errors':[e for e in manifest if 'json_error' in e]},indent=2))
