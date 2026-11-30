"""Cross-check the accelerated round loop against the actual original x86 code."""
from pathlib import Path
import sys, struct, random
HERE=Path(__file__).resolve().parent
sys.path.insert(0,str(HERE))
from emulate_startup import cipher_rounds
import pefile
from unicorn import Uc,UC_ARCH_X86,UC_MODE_32,UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EBP

pe=pefile.PE(str(HERE.parents[2]/"HappyWars.exe"))
base=pe.OPTIONAL_HEADER.ImageBase
size=(pe.OPTIONAL_HEADER.SizeOfImage+4095)&~4095
u=Uc(UC_ARCH_X86,UC_MODE_32)
u.mem_map(base,size)
u.mem_write(base,pe.get_memory_mapped_image())
u.mem_map(0x50000000,0x10000)
ebp=0x50008000
keyaddr=0x50001000
u.reg_write(UC_X86_REG_EBP,ebp)
u.hook_add(UC_HOOK_CODE,lambda machine,*_:machine.emu_stop(),begin=0x2dfeda9,end=0x2dfeda9)
r=random.Random(170)
for count in [0,1,2,16,32,64]:
    key=tuple(r.getrandbits(32) for _ in range(4))
    a,b,total=[r.getrandbits(32) for _ in range(3)]
    delta=0x9e3779b9
    for offset,value in [(4,total),(8,a),(12,b),(20,0),(24,keyaddr),(28,count),(32,delta)]:
        u.mem_write(ebp-offset,struct.pack("<I",value))
    u.mem_write(keyaddr,struct.pack("<IIII",*key))
    u.emu_start(0x2c92927,0,count=100000)
    got=tuple(struct.unpack("<I",u.mem_read(ebp-offset,4))[0] for offset in [8,12,4])
    expected=cipher_rounds(a,b,total,key,delta,count)
    assert got==expected,(count,got,expected)
    print(f"PASS original x86 vs accelerated rounds: {count}")
print("All cipher equivalence checks passed; original executable unchanged.")
