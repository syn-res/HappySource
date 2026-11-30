"""Read existing extracted movies and original containers; write private AS2 views."""
import hashlib
import json
import sys
import recover

sys.path.insert(0,str(recover.ROOT/'work/claude/goal'))
import as2_dis

def main():
    out=recover.HERE/'output/movies'
    out.mkdir(parents=True,exist_ok=True)
    rows=[]
    for archive,names in (('UI_NewHUD',('HUD.sgfx','HUD_true.sgfx','HUD_player.sgfx')),('UI_hud',('HUD.sgfx',))):
        for name in names:
            path=recover.ROOT/'work/claude/goal/sgfx'/archive/name
            rows.append(dict(path=path.relative_to(recover.ROOT).as_posix(),sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
            lines=[]
            movie=as2_dis.movie(path)
            for index,block in enumerate(as2_dis.action_blocks(movie)):
                lines.append(f'== block {index}')
                as2_dis.disasm(block,0,len(block),[],'',lines,None)
            dest=out/(archive+'_'+name+'.txt')
            text='\n'.join(lines)+'\n'
            dest.write_text(text,'utf-8')
            print(dest.name,len(text),'characters')
    (out/'manifest.json').write_text(json.dumps(rows,indent=2)+'\n','utf-8')

if __name__=='__main__':main()
