"""Locate native Squirrel registration triplets and cross-reference original Tutorial calls.

This is a structurally verified registration index, not proof that every wrapper's
argument conversions or downstream behavior have been recovered.
"""
import json
import re
import struct
import hashlib
from pathlib import Path
import recover

def main():
    im=recover.resolver.Image();rows=[]
    for match in re.finditer(rb'scr_[A-Za-z0-9_]+\x00',im.data):
        name=match.group()[:-1].decode('ascii')
        name_rva=im.pe.get_rva_from_offset(match.start())
        push=b'\x68'+struct.pack('<I',im.base+name_rva)
        offset=0
        while True:
            at=im.data.find(push,offset)
            if at<0:break
            offset=at+1
            window=im.data[at:at+20]
            rva=im.pe.get_rva_from_offset(at)
            if len(window)<20 or window[5]!=0x68 or not im.executable(rva):continue
            func=struct.unpack_from('<I',window,6)[0]
            extra={}
            if window[10]==0x68 and window[15]==0xe9:
                cont=struct.unpack_from('<I',window,11)[0]
                jump=im.base+rva+20+struct.unpack_from('<i',window,16)[0]
                pattern='three pushes then jump'
                raw=window
            elif window[10]==0xe9:
                target=rva+15+struct.unpack_from('<i',window,11)[0]
                if not im.executable(target):continue
                tail=im.read(target,10)
                if tail[0]!=0x68 or tail[5]!=0xe9:continue
                cont=struct.unpack_from('<I',tail,1)[0]
                jump=im.base+target+10+struct.unpack_from('<i',tail,6)[0]
                pattern='two pushes; jump to continuation-push and binder-jump'
                raw=window[:15]
                extra=dict(tail_rva=target,tail_bytes=tail.hex())
            else:continue
            if not all(im.executable(im.rva(x)) for x in (func,cont,jump)):continue
            rows.append(dict(name=name,name_rva=name_rva,registration_rva=rva,function_rva=func-im.base,
                             continuation_rva=cont-im.base,binder_rva=jump-im.base,bytes=raw.hex(),pattern=pattern,**extra))
    names={r['name'] for r in rows}
    host=(recover.ROOT/'src/runtime/sqhost.cpp').read_text('utf-8')
    host_names=set(re.findall(r'"(scr_[A-Za-z0-9_]+)"',host))
    calls={}
    for path in sorted((recover.ROOT/'work/codex/ui_followup/output/data/cam_TUTORIAL_01').glob('*.nut')):
        text=path.read_bytes().decode('cp932')
        # Remove strings and comments, retaining line breaks and positions.
        token=re.compile(r'@?"(?:\\.|""|[^"\\])*"|//[^\r\n]*|/\*.*?\*/',re.S)
        clean=token.sub(lambda m:''.join('\n' if c=='\n' else ' ' for c in m.group()),text)
        for call in re.finditer(r'\b(scr_[A-Za-z0-9_]+)\s*\(',clean):
            calls.setdefault(call.group(1),[]).append(dict(source=path.relative_to(recover.ROOT).as_posix(),line=clean.count('\n',0,call.start())+1))
    tutorial=[]
    for name,locations in sorted(calls.items()):
        tutorial.append(dict(name=name,calls=locations,host_name_literal=name in host_names,
                             registrations=[r for r in rows if r['name']==name]))
    result=dict(image_sha256=im.sha256,host_source_sha256=hashlib.sha256((recover.ROOT/'src/runtime/sqhost.cpp').read_bytes()).hexdigest(),registration_pattern='push name; push function; push continuation; jmp binder',
                registrations=rows,tutorial=tutorial,unmatched_tutorial=[r['name'] for r in tutorial if not r['registrations']],
                note='Exact registration bytes and executable-section targets validated. Call inventory is lexical with strings/comments removed; it does not establish reachability or complete native behavior. Host-name presence is not proof of implementation.')
    (recover.HERE/'output/script_registrations.json').write_text(json.dumps(result,indent=2)+'\n','utf-8')
    print('Registrations',len(rows),'Tutorial native names',len(calls),'matched',sum(bool(r['registrations']) for r in tutorial),
          'without host-name literal',sum(not r['host_name_literal'] for r in tutorial))
    for r in tutorial:
        if r['name'] in ('scr_SetDisableGimmickType','scr_PlayerIsCreateBody','scr_PlayerSetForceRespawnPosition','scr_PauseOn','scr_OpenDialog'):
            print(r['name'],[(hex(x['registration_rva']),hex(x['function_rva'])) for x in r['registrations']])

if __name__=='__main__':main()
