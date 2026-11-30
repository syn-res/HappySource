"""Recover literal Squirrel enum registrations from the decoded analysis PE.

Accept only a push-name/push-immediate/push-return/jmp registration sequence;
register-derived values are left unresolved rather than guessed from pool order.
"""
from pathlib import Path
import sys,struct,json,re,importlib.util,hashlib
HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
sys.path.insert(0,str(HERE/"deps"))
import pefile

spec=importlib.util.spec_from_file_location("old_gen",ROOT/"src/tools/gen_script_consts.py")
module=importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
original=(ROOT/"HappyWars.exe").read_bytes()
path=HERE/"native/output/HappyWars.native-analysis.exe"
b=path.read_bytes()
pe=pefile.PE(data=b)
base=pe.OPTIONAL_HEADER.ImageBase
records=[]
unresolved=[]
for fileoff,name in module.pool(original):
    if name.upper()!=name or "_" not in name:continue
    rva=pe.get_rva_from_offset(fileoff)
    needle=struct.pack("<I",base+rva)
    found=[]
    ambiguous=[]
    pos=0
    while True:
        pos=b.find(needle,pos)
        if pos<0:break
        start=pos-1
        pos+=4
        if start<0 or b[start]!=0x68:continue
        cursor=start+5
        if b[cursor]==0x6a:
            value=struct.unpack_from("<b",b,cursor+1)[0]; cursor+=2
        elif b[cursor]==0x68:
            value=struct.unpack_from("<i",b,cursor+1)[0]; cursor+=5
        else:continue
        if b[cursor]!=0x68 or b[cursor+5]!=0xe9:continue
        return_va=struct.unpack_from("<I",b,cursor+1)[0]
        jump_va=base+pe.get_rva_from_offset(cursor+5)+5+struct.unpack_from("<i",b,cursor+6)[0]
        # All verified literal registrations use this same native binder.
        if jump_va-base!=0xecd880:continue
        registration_rva=pe.get_rva_from_offset(start)
        registration_section=pe.get_section_by_rva(registration_rva)
        return_section=pe.get_section_by_rva(return_va-base)
        if not (registration_section and registration_section.Characteristics&0x20000000
                and return_section and return_section.Characteristics&0x20000000):
            ambiguous.append(dict(value=value,registration_rva=hex(registration_rva),
                                  reason="Literal pattern outside an executable section; execution not established"))
            continue
        found.append(dict(name=name,value=value,registration_rva=hex(registration_rva),
                          string_rva=hex(rva),binder_rva=hex(jump_va-base),
                          return_rva=hex(return_va-base),instruction_bytes=b[start:cursor+10].hex()))
    unique={x["value"] for x in found}
    if len(unique)==1:
        records.append(found[0])
    else:
        unresolved.append(dict(name=name,string_rva=hex(rva),reason="No unique supported executable literal registration",
                               ambiguous_patterns=ambiguous))
dedup={x["name"]:x for x in records}
records=sorted(dedup.values(),key=lambda x:x["name"])
prior_source=(ROOT/"src/runtime/script_consts.inc").read_bytes()
prior={name:int(value) for name,value in re.findall(r'\{"([A-Z0-9_]+)",\s*(-?\d+)\}',
       prior_source.decode("utf-8"))}
differences=[dict(name=x["name"],inferred=prior[x["name"]],recovered=x["value"],
                  registration_rva=x["registration_rva"]) for x in records
             if x["name"] in prior and prior[x["name"]]!=x["value"]]
report=dict(original_sha256=hashlib.sha256(original).hexdigest(),analysis_sha256=hashlib.sha256(b).hexdigest(),
            prior_table_sha256=hashlib.sha256(prior_source).hexdigest(),
            analysis_image_base=hex(base),binder_rva="0xecd880",recovered_count=len(records),
            unresolved_count=len(unresolved),prior_inferred_mismatches=len(differences),
            constants=records,unresolved=unresolved,differences_from_inferred=differences,
            method="Literal original x86 registration arguments; no enumeration-order inference")
(HERE/"recovered_script_constants.json").write_text(json.dumps(report,indent=2)+"\n","utf-8")
(HERE/"recovered_script_constants.inc").write_text(
    "// Original literal values recovered from the startup-decoded analysis image.\n"
    "// Review before integration; unresolved register-derived values are omitted.\n"+
    "".join(f'    {{"{x["name"]}", {x["value"]}}}, // native registration RVA {x["registration_rva"]}\n' for x in records),"utf-8")
print(f"Recovered {len(records)} literal constants; unresolved {len(unresolved)}; "
      f"{len(differences)} disagree with prior inferred values")
for x in records:
    if x["name"] in ["MESSAGE_GAME_SET_WIN_WHITE","MESSAGE_GAME_SET_WIN_BLACK","GAME_STATE_PLAYING","SCR_REBIRTH_TYPE_NORMAL","VK_RETURN"]:
        print(x)
