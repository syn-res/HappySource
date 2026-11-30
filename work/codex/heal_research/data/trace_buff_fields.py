"""Bounded read-only buff field instruction scan with instruction-aligned starts."""
from pathlib import Path
import hashlib
import json
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "work/codex/unpack/deps"))
import capstone
import pefile

image = ROOT / "work/codex/unpack/HappyWars.analysis.pe"
blob = image.read_bytes()
pe = pefile.PE(data=blob, fast_load=True)
BASE = pe.OPTIONAL_HEADER.ImageBase
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
def off(rva):
    return pe.get_offset_from_rva(rva)
def dis(rva, count=25):
    return [f"{i.address-BASE:08x} {i.bytes.hex():<20} {i.mnemonic} {i.op_str}"
            for i in list(md.disasm(blob[off(rva):off(rva)+count*12], BASE+rva))[:count]]
def string(va):
    start = off(va-BASE)
    return blob[start:blob.index(0, start)].decode("ascii", "replace")
out = {"image_sha256": hashlib.sha256(blob).hexdigest(), "strings":{}, "field_scans":{}, "traces":{}}
for rva in [0x13c7390,0x13c7374,0x13c7148,0x13c713c]:
    out["strings"][hex(rva)] = string(BASE+rva)
for disp in [0x1c4,0x144,0x140,0xc0]:
    pat = re.compile(rb"\xF3\x0F[\x10\x11\x58\x59][\x80-\xBF]" + re.escape(struct.pack("<I", disp)))
    found = []
    for section in pe.sections:
        if not section.Characteristics & 0x20000000:
            continue
        lo, hi = section.PointerToRawData, section.PointerToRawData+section.SizeOfRawData
        for match in pat.finditer(blob, lo, hi):
            rva = section.VirtualAddress + match.start()-lo
            found.append({"rva":hex(rva),"trace":dis(rva, 18)})
    out["field_scans"][hex(disp)] = found
for disp in [0x1c4]:
    pat = re.compile(rb"[\x8B\x89\x8D\xD9\xDB\xDD][\x80-\xBF]" + re.escape(struct.pack("<I", disp)))
    found = []
    for section in pe.sections:
        if not section.Characteristics & 0x20000000:
            continue
        lo, hi = section.PointerToRawData, section.PointerToRawData+section.SizeOfRawData
        for match in pat.finditer(blob, lo, hi):
            rva = section.VirtualAddress + match.start()-lo
            found.append({"rva":hex(rva),"trace":dis(rva, 18)})
    out["field_scans"][hex(disp)+"_general"] = found
for rva,count in [(0x84264f,30),(0x842bbf,32),(0x685a30,10),(0x6868ce,28),
                  (0x62b2d0,45),(0x62bbb1,15),(0x62bdf0,35),(0x84520a,15)]:
    out["traces"][hex(rva)] = dis(rva,count)
Path(__file__).with_name("buff_field_traces.json").write_text(json.dumps(out,indent=2)+"\n",encoding="utf8")
print(out["strings"])
for k,v in out["field_scans"].items():
    print(k,len(v),[x["rva"] for x in v])
