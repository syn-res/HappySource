"""Read-only native xref/disassembly research helper; outputs only to stdout."""
from pathlib import Path
import sys, struct, re
ROOT=Path(__file__).resolve().parents[4]
sys.path.insert(0,str(ROOT/'work/codex/unpack/deps'))
import pefile,capstone
IMAGE=ROOT/'work/codex/unpack/HappyWars.analysis.pe'
data=IMAGE.read_bytes(); pe=pefile.PE(data=data,fast_load=True); BASE=pe.OPTIONAL_HEADER.ImageBase
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
def off_rva(o):
 for s in pe.sections:
  if s.PointerToRawData<=o<s.PointerToRawData+s.SizeOfRawData:return o-s.PointerToRawData+s.VirtualAddress
def rva_off(r):
 for s in pe.sections:
  if s.VirtualAddress<=r<s.VirtualAddress+s.SizeOfRawData:return r-s.VirtualAddress+s.PointerToRawData
def section(r):
 for s in pe.sections:
  if s.VirtualAddress<=r<s.VirtualAddress+s.SizeOfRawData:return s.Name.rstrip(b'\0').decode(),bool(s.Characteristics&0x20000000)
def refs(va):
 needle=struct.pack('<I',va); at=0
 while True:
  o=data.find(needle,at)
  if o<0:break
  r=off_rva(o)
  if r is not None:yield r
  at=o+1
def dis(r,count=50):
 o=rva_off(r)
 for idx,i in enumerate(md.disasm(data[o:o+count*10],BASE+r)):
  print(f'{i.address-BASE:08x}: {i.bytes.hex():24s} {i.mnemonic} {i.op_str}')
  if idx>=count-1:break
def words(r,count=20):
 o=rva_off(r)
 for q in range(count):
  v=struct.unpack_from('<I',data,o+4*q)[0]; t=rva_off(v-BASE); text=''
  if t is not None:
   b=data[t:t+100].split(b'\0')[0]
   if all(32<=x<127 for x in b):text=repr(b)
  print(f'{r+4*q:08x}: {v:08x} {text}')
if __name__=='__main__':
 mode=sys.argv[1]
 if mode=='strings':
  pat=re.compile(sys.argv[2].encode(),re.I)
  for m in re.finditer(rb'[ -~]{4,}\x00',data):
   if pat.search(m[0]):
    r=off_rva(m.start()); print(hex(r),repr(m[0][:-1]),[(hex(x),section(x)) for x in refs(BASE+r)] if r is not None else [])
 elif mode=='refs':
  r=int(sys.argv[2],0)
  for x in refs(BASE+r):print(hex(x),section(x))
 elif mode=='words':words(int(sys.argv[2],0),int(sys.argv[3]) if len(sys.argv)>3 else 20)
 elif mode=='calls':
  dst=int(sys.argv[2],0)
  for s in pe.sections:
   if not s.Characteristics&0x20000000:continue
   a=s.PointerToRawData; end=a+s.SizeOfRawData-5
   while True:
    o=data.find(b'\xe8',a,end)
    if o<0:break
    r=off_rva(o); rel=struct.unpack_from('<i',data,o+1)[0]
    if r+5+rel==dst:print(hex(r)); dis(r-20,20)
    a=o+1
 elif mode=='skillcmp':
  lo=rva_off(0x630000); hi=rva_off(0x6c0000)
  for o in range(lo,hi):
   if data[o:o+1]!=b'\x83':continue
   for i in md.disasm(data[o:o+9],BASE+off_rva(o),count=1):
    if i.mnemonic=='cmp' and i.op_str.endswith(', 0x1f'):
     p=data.rfind(b'\x55\x8b\xec',max(lo,o-0x5000),o)
     print(hex(off_rva(o)),i.op_str,'func',hex(off_rva(p)) if p>=0 else '?')
 else:dis(int(sys.argv[2],0),int(sys.argv[3]) if len(sys.argv)>3 else 50)
