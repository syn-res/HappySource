"""Independently read original BFBR/BRES HUDs and catalogue named SWF timelines.

Paths enumerate placements across all frames, not a claim that every clip is
simultaneously alive. No game resource or Claude extraction is written.
"""
import hashlib
import json
import struct
import sys
import recover

sys.path.insert(0,str(recover.ROOT))
sys.path.insert(0,str(recover.ROOT/'work/claude'))
sys.path.insert(0,str(recover.ROOT/'work/claude/goal'))
import bfbr_decode
import bres
import as2_dis

class Bits:
    def __init__(self,data,pos):self.data=data;self.bit=pos*8
    def get(self,n):
        v=0
        for _ in range(n):
            v=(v<<1)|((self.data[self.bit//8]>>(7-self.bit%8))&1)
            self.bit+=1
        return v
    def skip(self,n):self.bit+=n
    def aligned(self):return (self.bit+7)//8

def place(data,code):
    f1=data[0];f2=data[1] if code==70 else 0
    pos=2 if code==70 else 1
    depth=struct.unpack_from('<H',data,pos)[0];pos+=2
    if code==70 and ((f2&8) or ((f2&16) and (f1&2))):pos=data.index(0,pos)+1
    char=None
    if f1&2:char=struct.unpack_from('<H',data,pos)[0];pos+=2
    if f1&4:
        b=Bits(data,pos)
        if b.get(1):b.skip(b.get(5)*2)
        if b.get(1):b.skip(b.get(5)*2)
        b.skip(b.get(5)*2);pos=b.aligned()
    if f1&8:
        b=Bits(data,pos);add=b.get(1);mul=b.get(1);n=b.get(4)
        b.skip(n*4*(add+mul));pos=b.aligned()
    if f1&16:pos+=2
    name=None
    if f1&32:name=as2_dis.cstr(data,pos)[0]
    return dict(depth=depth,character=char,name=name,move=bool(f1&1))

def graph(movie):
    nodes={};exports=[]
    def walk(start,end,owner,frames):
        node=nodes.setdefault(owner,dict(character=owner,frame_count=frames,placements=[],labels=[],scripts=[]))
        frame=1;depths={};pos=start
        while pos<end:
            h=struct.unpack_from('<H',movie,pos)[0];pos+=2
            code,size=h>>6,h&63
            if size==63:size=struct.unpack_from('<I',movie,pos)[0];pos+=4
            assert pos+size<=end
            data=movie[pos:pos+size]
            if code==39:
                char,count=struct.unpack_from('<HH',data)
                walk(pos+4,pos+size,char,count)
            elif code in (26,70):
                row=place(data,code)
                old=depths.get(row['depth'],{})
                if row['character'] is None:row['character']=old.get('character')
                if row['name'] is None:row['name']=old.get('name')
                depths[row['depth']]=row
                if row['name']:node['placements'].append(dict(**row,frame=frame))
            elif code==28:depths.pop(struct.unpack_from('<H',data)[0],None)
            elif code==43:node['labels'].append(dict(frame=frame,label=as2_dis.cstr(data,0)[0]))
            elif code==56:
                at=2
                for _ in range(struct.unpack_from('<H',data)[0]):
                    char=struct.unpack_from('<H',data,at)[0];name,at=as2_dis.cstr(data,at+2)
                    exports.append(dict(character=char,name=name))
            elif code in (12,59):
                block=data[2:] if code==59 else data
                lines=[];as2_dis.disasm(block,0,len(block),[],'',lines,None)
                node['scripts'].append(dict(frame=frame,functions=[x for x in lines if x.startswith('function ')],
                                             text='\n'.join(lines)))
            elif code==1:frame+=1
            pos+=size
            if code==0:break
    nb=movie[8]>>3;pos=8+(5+4*nb+7)//8
    frames=struct.unpack_from('<H',movie,pos+2)[0]
    walk(pos+4,len(movie),0,frames)
    paths=[]
    def expand(owner,prefix,parents):
        if owner in parents:return
        node=nodes.get(owner)
        if not node:return
        seen=set()
        for row in node['placements']:
            key=row['name'],row['character']
            if key in seen:continue
            seen.add(key);path=prefix+'.'+row['name']
            child=nodes.get(row['character'],{})
            paths.append(dict(path=path,character=row['character'],parent_character=owner,
                              placed_frame=row['frame'],frame_count=child.get('frame_count'),
                              labels=child.get('labels',[])))
            expand(row['character'],path,parents+(owner,))
    expand(0,'_root',())
    return dict(timelines=list(nodes.values()),paths=paths,exports=exports)

def main():
    out=recover.HERE/'output/movies';out.mkdir(parents=True,exist_ok=True)
    manifest=[]
    for archive,names in (('UI_NewHUD',('HUD.sgfx','HUD_true.sgfx','HUD_player.sgfx')),('UI_hud',('HUD.sgfx',))):
        source=recover.ROOT/'Data/scaleform'/(archive+'.bres')
        encrypted=source.read_bytes();clear=bfbr_decode.decode_bfbr(encrypted)
        chunks=bres.parse(clear);entries={name:(size,payload) for name,cmd,size,f,payload in bres.files(chunks)}
        for name in names:
            size,payload=entries[name];payload=payload[:size]
            peer=recover.ROOT/'work/claude/goal/sgfx'/archive/name
            assert peer.read_bytes()==payload,(archive,name,'peer extraction differs')
            movie=as2_dis.movie(peer)
            result=graph(movie)
            row=dict(source=source.relative_to(recover.ROOT).as_posix(),source_sha256=hashlib.sha256(encrypted).hexdigest(),
                     decoded_bres_sha256=hashlib.sha256(clear).hexdigest(),movie=name,
                     movie_sha256=hashlib.sha256(payload).hexdigest(),peer_extraction_matches_original=True,
                     timeline_count=len(result['timelines']),path_count=len(result['paths']))
            (out/(archive+'_'+name+'.graph.json')).write_text(json.dumps(dict(**row,**result),indent=2)+'\n','utf-8')
            manifest.append(row);print(archive,name,row['timeline_count'],row['path_count'])
    (out/'original_manifest.json').write_text(json.dumps(manifest,indent=2)+'\n','utf-8')

if __name__=='__main__':main()
