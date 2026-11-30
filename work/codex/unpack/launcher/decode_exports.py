from pathlib import Path
import sys
ROOT=Path(__file__).resolve().parents[4]
sys.path.insert(0,str(ROOT/'work/codex/unpack/deps'))
import pefile
from capstone import Cs,CS_ARCH_X86,CS_MODE_32
b=(ROOT/'LauncherDll.dll').read_bytes(); p=pefile.PE(data=b); base=p.OPTIONAL_HEADER.ImageBase
md=Cs(CS_ARCH_X86,CS_MODE_32); md.skipdata=True
out=[]
for lo,hi in [(0x10045340,0x10045840),(0x10046180,0x10046930)]:
 off=p.get_offset_from_rva(lo-base); end=p.get_offset_from_rva(hi-base)
 out.append(f'RANGE {lo:08x}-{hi:08x}')
 out += [f'{i.address:08x} {i.bytes.hex():<24} {i.mnemonic} {i.op_str}' for i in md.disasm(b[off:end],lo)]
file=Path(__file__).parent/'decode_exports.asm'; file.write_text('\n'.join(out),'utf-8'); print('\n'.join(out))
