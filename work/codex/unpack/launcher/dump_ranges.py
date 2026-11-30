from pathlib import Path
import sys, struct
ROOT=Path(__file__).resolve().parents[4]
sys.path.insert(0,str(ROOT/'work/codex/unpack/deps'))
import pefile
from capstone import Cs,CS_ARCH_X86,CS_MODE_32
b=(ROOT/'LauncherDll.dll').read_bytes(); p=pefile.PE(data=b); base=p.OPTIONAL_HEADER.ImageBase
md=Cs(CS_ARCH_X86,CS_MODE_32); md.skipdata=True
out=[]
for lo,hi in [(0x10029b00,0x1002a450),(0x100065b0,0x100068b0),(0x100832b0,0x10083590),(0x10083ad0,0x10083b30)]:
 off=p.get_offset_from_rva(lo-base); end=p.get_offset_from_rva(hi-base)
 out.append(f'RANGE {lo:08x}-{hi:08x}')
 if lo>=0x10080000:
  for at in range(off,end,4):
   x=struct.unpack_from('<I',b,at)[0]
   out.append(f'{base+p.get_rva_from_offset(at):08x}: {x:08x}')
 else:
  out += [f'{i.address:08x} {i.bytes.hex():<20} {i.mnemonic} {i.op_str}' for i in md.disasm(b[off:end],lo)]
file=Path(__file__).parent/'launcher_selected.asm'; file.write_text('\n'.join(out),'utf-8'); print('\n'.join(out))
