"""Derive field names, default literals and display indices from original code."""
from __future__ import annotations
import hashlib
import json
import struct
import sys
import recover
from recover import resolver

def instructions(image, start, end):
    result=[]
    while start < end:
        ins=image.instruction(start)
        if ins is None: raise ValueError(hex(start))
        result.append(ins)
        start+=ins.size
    assert start==end
    return result

def extract(image):
    field_names={}
    evidence={}
    last_offset=None
    # Registration creates a descriptor with the pointer to this+offset and
    # the subsequent literal field name. Both descriptor forms are checked.
    for ins in instructions(image,0x85a7a0,0x85b8b9):
        ops=ins.operands
        if ins.mnemonic=='add' and len(ops)==2 and ops[1].type==resolver.cs.CS_OP_IMM and 0x3c<=ops[1].imm<=0xec:
            last_offset=ops[1].imm
        if ins.mnemonic=='push' and ops[0].type==resolver.cs.CS_OP_IMM:
            address=ops[0].imm-image.base
            if address in (0x13aa204,0x13a1914,0x13abf68) or 0x13cc410<=address<=0x13cc618:
                name=image.read(address,100).split(b'\0')[0].decode('ascii')
                assert last_offset is not None
                assert last_offset not in field_names,(name,hex(last_offset))
                field_names[last_offset]=name
                evidence[last_offset]=ins.address-image.base
    assert len(field_names)==45,len(field_names)
    defaults={}
    src_float=None
    ctor=instructions(image,0x85c320,0x85c544)
    for n,ins in enumerate(ctor):
        ops=ins.operands
        if ins.mnemonic=='movss' and ops[0].type==resolver.cs.CS_OP_REG and ops[1].type==resolver.cs.CS_OP_MEM:
            src_float=struct.unpack('<f',image.read(ops[1].mem.disp-image.base,4))[0]
        if ins.mnemonic not in ('mov','movss') or len(ops)!=2 or ops[0].type!=resolver.cs.CS_OP_MEM:
            continue
        dst,src=ops
        if not dst.mem.base or dst.mem.disp not in field_names: continue
        if src.type==resolver.cs.CS_OP_IMM: value=src.imm
        elif ins.mnemonic=='movss': value=src_float
        else: continue
        defaults[dst.mem.disp]=dict(value=value,store_rva=ins.address-image.base,width=dst.size)
    assert len(defaults)==45,len(defaults)
    # Derive index order from the original getter's copy to a contiguous cache.
    indices={}
    previous=None
    for ins in instructions(image,0xa1b12a,0xa1b38e):
        ops=ins.operands
        if ins.mnemonic in ('mov','movzx','cvttss2si') and ops[0].type==resolver.cs.CS_OP_REG and ops[1].type==resolver.cs.CS_OP_MEM and ops[1].mem.base:
            if ops[1].mem.disp in field_names: previous=ops[1].mem.disp
        elif ins.mnemonic=='mov' and ops[0].type==resolver.cs.CS_OP_MEM and not ops[0].mem.base:
            address=ops[0].mem.disp-image.base
            if 0x1d84b58<=address<=0x1d84c08:
                assert previous is not None
                indices[previous]=(address-0x1d84b58)//4
    assert len(indices)==45,len(indices)
    result=[]
    for offset,name in sorted(field_names.items()):
        result.append(dict(name=name,offset=offset,display_index=indices[offset],
                           registration_rva=evidence[offset],**defaults[offset]))
    return result

def launcher_contract(image,fields):
    names={}
    last=None
    for ins in instructions(image,0x851ad0,0x8529d1):
        ops=ins.operands
        if ins.mnemonic=='mov' and len(ops)==2 and ops[1].type==resolver.cs.CS_OP_MEM and ops[1].mem.disp==-0x3c4:
            last=0
        elif ins.mnemonic=='add' and ops[0].reg!=resolver.x86.X86_REG_ESP and ops[1].type==resolver.cs.CS_OP_IMM and 0<=ops[1].imm<=0x9c:
            last=ops[1].imm
        elif ins.mnemonic=='push' and ops[0].type==resolver.cs.CS_OP_IMM:
            rva=ops[0].imm-image.base
            if 0x13cb17c<=rva<=0x13cb394:
                name=image.read(rva,80).split(b'\0')[0].decode('ascii')
                assert last not in names,(name,last)
                names[last]=name
    assert len(names)==40,len(names)
    by_offset={r['offset']:r['name'] for r in fields}
    rows=[]
    code=instructions(image,0xa1bc79,0xa1bfeb)
    for a,b in zip(code,code[1:]):
        if a.mnemonic not in ('mov','movzx') or b.mnemonic!='mov':continue
        dst,src=a.operands
        out,reg=b.operands
        if dst.type!=resolver.cs.CS_OP_REG or src.type!=resolver.cs.CS_OP_MEM or src.mem.base!=resolver.x86.X86_REG_EAX:continue
        if out.type!=resolver.cs.CS_OP_MEM or out.mem.base!=resolver.x86.X86_REG_EDX or reg.type!=resolver.cs.CS_OP_REG or reg.reg!=dst.reg:continue
        source=src.mem.disp
        if source<0:continue
        target=out.mem.disp
        if target not in by_offset:continue
        name=('KeyConf.'+names[source-12]) if source-12 in names else {0xc0:'ControlMode',0xbc:'SkillScrollDirection'}[source]
        rows.append(dict(source=name,source_root_offset=source,target=by_offset[target],
                         target_offset=target,copy_rva=b.address-image.base,width=out.size))
    assert len(rows)==42,len(rows)
    return dict(key_fields=[dict(offset=k,name=v) for k,v in sorted(names.items())],overrides=rows)

def main():
    image=resolver.Image()
    rows=extract(image)
    sys.path.insert(0,str(recover.ROOT))
    import bfbr_decode
    path=recover.ROOT/'Data/json/game/KeyboardCustomize.json'
    source=path.read_bytes()
    payload=bfbr_decode.decode_bfbr(source,return_metadata=True)
    strict=bfbr_decode.strict_json(payload.data,return_metadata=True)
    data=json.loads(strict.data)['JsonGameEnvironment']['keyboard_']['Default']
    for row in rows:
        row['table_has_field']=row['name'] in data
        row['table_value']=data.get(row['name'])
        row['without_launcher']=data.get(row['name'],row['value'])
    contract=dict(image_sha256=image.sha256,image_base=image.base,
                  keyboard_source_sha256=hashlib.sha256(source).hexdigest(),
                  source_encoding=strict.source_encoding,adler_recovered=payload.recovered_adler,
                  fields=rows,launcher=launcher_contract(image,rows),
                  key_name_codes=[dict(index=n,code=struct.unpack('<I',image.read(0x13f53f0+n*4,4))[0]) for n in range(106)],
                  table_unregistered_fields={k:v for k,v in data.items() if k not in {r['name'] for r in rows}},
                  mode=dict(default=0,beginner=1,other_values='neither named predicate; not a validated third mode',
                            getter_rva=0xe1a7c0,default_predicate_rva=0x4ec930,beginner_predicate_rva=0x4ec9a0),
                  unresolved=['Exact original [camTurn] macro expansion; no ASCII/UTF16 camTurn field/token in this image.',
                              'Composite localized [move] macro expansion; native single-key lookup returns empty for code 0, actual WASD input path is recovered.',
                              'Complete downstream action/UI effects of every mode-dependent call site.'])
    (recover.HERE/'output/contract.json').write_text(json.dumps(contract,indent=2)+'\n','utf-8')
    for r in rows:
        print(f"{r['display_index']:2} +{r['offset']:02x} {r['name']:25} compiled={r['value']!r} table={r['table_value']!r}")

if __name__=='__main__':main()
