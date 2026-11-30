"""Read-only native effect evidence probes against the fixed analysis image."""
from pathlib import Path
import struct
import sys
ROOT=Path(__file__).resolve().parents[4]
sys.path.insert(0,str(ROOT/'work/codex/heal_research/tools'))
import pe_trace as p

OUT=Path(__file__).resolve().parent
lines=[]
def emit(text):lines.append(text)
def dis(rva,size):lines.extend(p.dis(rva,size))

emit('Name table and pointers, all addresses RVA unless explicitly VA')
for i in range(17):
    va=struct.unpack_from('<I',p.blob,p.off(0x168D7E0)+i*4)[0]
    pos=p.off(va-p.BASE)
    name=p.blob[pos:pos+80].split(b'\0')[0].decode('ascii')
    emit(f'{i}: {name}, string {va-p.BASE:#x}, exec refs {list(map(hex,p.refs(va)))}')
emit(f'Name table refs {list(map(hex,p.refs(0x1168D7E0)))}')
for rva,size in [(0x75E250,700),(0x7647F0,700),(0x7D1BB0,550),(0xB7C9B0,350)]:
    emit(f'\n## {rva:#x}')
    dis(rva,size)
emit('\n## Nearby name table addresses: executable absolute reference candidates')
for va in range(0x1168D780,0x1168D840,4):
    rr=list(p.refs(va))
    if rr:emit(f'VA {va:#x}: {list(map(hex,rr))}')
for rva,size in [(0xB7C870,320),(0x75E500,1300),(0x75E8B0,900)]:
    emit(f'\n## {rva:#x}')
    dis(rva,size)
(OUT/'initial_native.txt').write_text('\n'.join(lines)+'\n','utf-8')
print(f'Saved {len(lines)} lines')

lines=[]
names=['Generator','Emitter','Translate','Rotate','Scale','Clip','Normal','VertexColor','VertexColorTail','RenderState','TextureFile','Material','SpriteAnim','TextureAnim','SpriteSetting','LineSetting','ModelSetting']
for i,name in enumerate(names):
    branch=struct.unpack_from('<I',p.blob,p.off(0x7A936C)+4*i)[0]-p.BASE
    code=list(p.md.disasm(p.blob[p.off(branch):p.off(branch)+32],p.BASE+branch))
    call=next(ins for ins in code if ins.mnemonic=='call')
    reader=int(call.op_str,16)-p.BASE
    emit(f'\n## {i} {name} branch {branch:#x} reader {reader:#x}')
    dis(reader,1500)
for rva,size in [(0x7D0EB0,650),(0x7D0480,500),(0x7D07A0,500),(0x7D0A30,500)]:
    emit(f'\n## leaf reader {rva:#x}')
    dis(rva,size)
(OUT/'all_readers.txt').write_text('\n'.join(lines)+'\n','utf-8')
print(f'Saved {len(lines)} reader lines')
