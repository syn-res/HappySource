"""Small address-preserving queries for native charge and reaction evidence."""
from pathlib import Path
import sys
import struct
ROOT=Path(__file__).resolve().parents[4]
sys.path.insert(0,str(ROOT/'work/codex/heal_research/tools'))
import pe_trace as p

lines=[]
for target in [0x6b4b60,0x6b4ce0,0x6b4d20,0x6aaaf0,0x6aaa00]:
    lines.append(f'## References to {target:x}')
    for rva in p.refs(p.BASE+target,executable=False):
        lines.append(f'reference {rva:x}')
        off=p.off(rva)
        vals=struct.unpack_from('<17I',p.blob,off-32)
        lines.append('words: '+' '.join(f'{v-p.BASE:08x}' if p.BASE<=v<p.BASE+p.pe.OPTIONAL_HEADER.SizeOfImage else f'raw:{v:08x}' for v in vals))
for target,size in [(0x6aa9e0,180),(0x698b50,180),(0x87de9f,75),(0x6b4d20,85),(0x251a90,130),(0x6b4a90,210)]:
    lines.append(f'## Disassembly {target:x}')
    lines+=p.dis(target,size)
Path(__file__).with_name('state_bindings.txt').write_text('\n'.join(lines)+'\n',encoding='utf8')
print('\n'.join(lines[:32]))
