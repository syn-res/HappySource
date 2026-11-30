from pathlib import Path
import sys, re, json, struct, hashlib
ROOT=Path(__file__).resolve().parents[4]
sys.path.insert(0,str(ROOT/'work/codex/unpack/deps'))
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
p=ROOT/'LauncherDll.dll'; b=p.read_bytes(); pe=pefile.PE(data=b); base=pe.OPTIONAL_HEADER.ImageBase
md=Cs(CS_ARCH_X86,CS_MODE_32); md.skipdata=True
sections=[dict(name=s.Name.rstrip(b'\0').decode(),va=base+s.VirtualAddress,raw=s.PointerToRawData,size=s.SizeOfRawData) for s in pe.sections]
def offset_va(o):
 for s in sections:
  if s['raw']<=o<s['raw']+s['size']:return s['va']+o-s['raw']
def va_offset(va):return pe.get_offset_from_rva(va-base)
strings=[]
for m in re.finditer(rb'[\x20-\x7e]{5,}',b):
 s=m.group().decode()
 if any(w in s.lower() for w in ['tick fix','gameSetting'.lower(),'frame timer','sub_','not the 1.63','fps60','hw_game','parent is happywarslauncher','bytes','code not as expected']):
  va=offset_va(m.start()); ptr=struct.pack('<I',va) if va else b''
  refs=[x.start() for x in re.finditer(re.escape(ptr),b)] if ptr else []
  strings.append(dict(offset=m.start(),va=va,text=s,refs=refs))
out=[]
for s in strings:
 for r in s['refs']:
  va=offset_va(r)
  if va is None:continue
  start=max(0,r-120); end=min(len(b),r+240)
  code='\n'.join(f'{i.address:08x} {i.bytes.hex():<20} {i.mnemonic} {i.op_str}' for i in md.disasm(b[start:end],offset_va(start)))
  out.append(f"STRING {s['text']} @ {s['va']:08x}, REF file {r:x} VA {va:08x}\n{code}\n")
here=Path(__file__).parent
(here/'launcher_strings_xrefs.json').write_text(json.dumps(dict(sha256=hashlib.sha256(b).hexdigest(),image_base=base,sections=sections,strings=strings),indent=2),'utf-8')
(here/'launcher_xrefs.asm').write_text('\n'.join(out),'utf-8')
print('base',hex(base),'sections',sections)
print('strings',len(strings),'xrefs',len(out))
for s in strings:print(s['text'],[hex(offset_va(r) or 0) for r in s['refs']])
