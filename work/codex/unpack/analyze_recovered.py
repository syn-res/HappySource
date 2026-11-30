"""Verify independent signatures and index recovered gameplay string references."""
from pathlib import Path
import sys,struct,json,hashlib,math
from collections import Counter
HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
sys.path.insert(0,str(HERE/"deps"))
import pefile
from capstone import Cs,CS_ARCH_X86,CS_MODE_32

original=(ROOT/"HappyWars.exe").read_bytes()
path=HERE/"native/output/HappyWars.native-analysis.exe"
blob=path.read_bytes()
pe=pefile.PE(data=blob)
old=pefile.PE(data=original)
base=pe.OPTIONAL_HEADER.ImageBase
md=Cs(CS_ARCH_X86,CS_MODE_32)

def entropy(data):
    c=Counter(data); n=len(data)
    return -sum((v/n)*math.log2(v/n) for v in c.values()) if n else 0

signatures={0xd8de20:bytes.fromhex("558bec83ec08"),
            0xc48756:bytes.fromhex("837df40b0f8db7010000"),
            0xdf85a0:bytes.fromhex("558bec6aff")}
checks=[]
for rva,expected in signatures.items():
    off=pe.get_offset_from_rva(rva)
    actual=blob[off:off+len(expected)]
    checks.append(dict(rva=hex(rva),expected=expected.hex(),actual=actual.hex(),
                       passed=actual==expected,original=original[off:off+len(expected)].hex()))
assert all(c["passed"] for c in checks),checks

section_stats=[]
for a,b in zip(old.sections,pe.sections):
    src=original[a.PointerToRawData:a.PointerToRawData+a.SizeOfRawData]
    dst=blob[b.PointerToRawData:b.PointerToRawData+b.SizeOfRawData]
    section_stats.append(dict(name=b.Name.rstrip(b"\0").decode(),rva=hex(b.VirtualAddress),
                              bytes=len(dst),changed_bytes=sum(x!=y for x,y in zip(src,dst)),
                              original_entropy=round(entropy(src),4),analysis_entropy=round(entropy(dst),4)))

names=[b"MoveSpeed",b"TotalMoveSpeed",b"guardSpeedRate_",b"turnSpeed_",b"fallDieY_",
       b"scr_BotPlayer",b"scr_SetTimerCallback",b"heal",b"Heal",b"ConstructSpeed",
       b"rocketmanAntigravityRate_",b"Gravity",b"gravity"]
records=[]
listing=[]
for name in names:
    search=0; occurrences=0
    while True:
        off=blob.find(name+b"\0",search)
        if off<0:break
        search=off+len(name)+1
        if off and blob[off-1]!=0:continue
        occurrences+=1
        rva=pe.get_rva_from_offset(off)
        va=base+rva
        pointer=struct.pack("<I",va)
        refs=[]; cursor=0
        while True:
            pos=blob.find(pointer,cursor)
            if pos<0:break
            cursor=pos+4
            try: ref_rva=pe.get_rva_from_offset(pos)
            except Exception:continue
            section=pe.get_section_by_rva(ref_rva)
            code=bool(section and section.Characteristics&0x20000000)
            refs.append(dict(file_offset=hex(pos),rva=hex(ref_rva),in_executable_section=code))
            if code:
                start=blob.rfind(b"\x55\x8b\xec",max(section.PointerToRawData,pos-2000),pos)
                if start<0:start=max(section.PointerToRawData,pos-40)
                end=min(pos+230,len(blob))
                listing.append(f"\nSTRING {name.decode()} RVA {rva:x}; REF RVA {ref_rva:x}; nearest frame prologue file {start:x}\n")
                for ins in md.disasm(blob[start:end],base+pe.get_rva_from_offset(start)):
                    listing.append(f"{ins.address:08x} (RVA {ins.address-base:08x}) {ins.bytes.hex():<22} {ins.mnemonic} {ins.op_str}\n")
        records.append(dict(name=name.decode(),file_offset=hex(off),rva=hex(rva),
                            analysis_va=hex(va),references=refs))

out=dict(original_sha256=hashlib.sha256(original).hexdigest(),analysis_sha256=hashlib.sha256(blob).hexdigest(),
         original_image_base=hex(old.OPTIONAL_HEADER.ImageBase),analysis_image_base=hex(base),
         independent_launcher_signatures=checks,sections=section_stats,gameplay_string_references=records,
         caveat="Analysis-only PE after two startup helpers; not reconstructed source, not demonstrated runnable; native relocation effects included in changed-byte counts.")
(HERE/"recovered_verification.json").write_text(json.dumps(out,indent=2)+"\n","utf-8")
(HERE/"recovered_references.asm").write_text("".join(listing),"utf-8")
print(json.dumps({k:out[k] for k in out if k!="gameplay_string_references"},indent=2))
print("Gameplay references indexed:",len(records))
