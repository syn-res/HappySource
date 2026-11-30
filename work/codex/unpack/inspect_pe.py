"""Read-only original executable import/TLS/entrypoint analysis."""
from pathlib import Path
import sys
import json
import hashlib

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).resolve().parent / "deps"))
import pefile
import capstone

path = ROOT / "HappyWars.exe"
p = pefile.PE(str(path))
b = path.read_bytes()
base = p.OPTIONAL_HEADER.ImageBase
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
imports = {entry.dll.decode(): [imp.name.decode() if imp.name else f"ordinal:{imp.ordinal}"
           for imp in entry.imports] for entry in getattr(p, "DIRECTORY_ENTRY_IMPORT", [])}
print(json.dumps(imports, indent=2))
tls = getattr(p, "DIRECTORY_ENTRY_TLS", None)
if tls:
    print("TLS", tls.struct.dump())
    off = p.get_offset_from_rva(tls.struct.AddressOfCallBacks-base)
    callbacks = []
    for i in range(32):
        va = int.from_bytes(b[off+i*4:off+i*4+4], "little")
        if not va:
            break
        callbacks.append(va)
else:
    callbacks = []
print("TLS callbacks", [hex(x) for x in callbacks])
print("Imports", len(imports), "entry",hex(base+p.OPTIONAL_HEADER.AddressOfEntryPoint))
for rva in [p.OPTIONAL_HEADER.AddressOfEntryPoint, 0x3630a4, 0xcb255e]:
    print("\nCODE", hex(base+rva))
    off = p.get_offset_from_rva(rva)
    for ins in md.disasm(b[off:off+160], base+rva):
        print(f"{ins.address:08x}: {ins.bytes.hex():<20} {ins.mnemonic} {ins.op_str}")
out = {"sha256":hashlib.sha256(b).hexdigest(), "image_base":base,
       "image_size":p.OPTIONAL_HEADER.SizeOfImage,
       "entrypoint_rva":p.OPTIONAL_HEADER.AddressOfEntryPoint,
       "imports":imports, "tls_callbacks":callbacks}
(Path(__file__).resolve().parent / "original_pe.json").write_text(json.dumps(out,indent=2)+"\n","utf-8")
