"""Print a small x86 disassembly from an original or analysis PE (read-only)."""
from pathlib import Path
import sys
sys.path.insert(0,str(Path(__file__).resolve().parent / "deps"))
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

path = Path(sys.argv[1])
pe = pefile.PE(str(path))
blob = path.read_bytes()
md = Cs(CS_ARCH_X86,CS_MODE_32)
for raw in sys.argv[2:]:
    address=int(raw,0)
    if address < pe.OPTIONAL_HEADER.ImageBase:
        address+=pe.OPTIONAL_HEADER.ImageBase
    rva=address-pe.OPTIONAL_HEADER.ImageBase
    off=pe.get_offset_from_rva(rva)
    print(f"\nVA {address:08x}, file {off:x}")
    for ins in md.disasm(blob[off:off+256],address):
        print(f"{ins.address:08x}: {ins.bytes.hex():<24} {ins.mnemonic} {ins.op_str}")
        if ins.mnemonic in ("jmp","ret"):
            break
