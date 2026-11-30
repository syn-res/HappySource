"""Produce and verify a review patch for the seven native Tutorial registrations."""
import difflib
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
OUT = HERE/'output'
PREVIEW = HERE/'constants_preview'
DATA = Path('src/tools/data/recovered_script_constants.json')
GENERATOR = Path('src/tools/gen_script_consts.py')
INCLUDE = Path('src/runtime/script_consts.inc')
NATIVE_TRACES = ('enum_ram','enum_kill','enum_launch','enchant_ref2','enum_fire','enum_wall','enum_camera')

def write_preview(relative, contents):
    target = PREVIEW/relative
    target.parent.mkdir(parents=True,exist_ok=True)
    target.write_text(contents,encoding='utf-8',newline='\n')

def parse_include(contents):
    rows = re.findall(r'\{"([A-Z0-9_]+)",\s*(-?\d+)\}', contents)
    assert len(rows)==len({name for name,_ in rows}), 'Duplicate constant name'
    return {name:int(value) for name,value in rows}

def main():
    evidence=json.loads((OUT/'focused_native_checks.json').read_text('utf-8'))
    original={path:(ROOT/path).read_text('utf-8') for path in (DATA,GENERATOR,INCLUDE)}
    table=json.loads(original[DATA])
    assert table['analysis_sha256']==evidence['image_sha256']
    exe=ROOT/'HappyWars.exe'
    assert hashlib.sha256(exe.read_bytes()).hexdigest()==table['original_sha256']
    verified={row['name']:row['value'] for row in evidence['registrations']}
    for trace_name,registration in zip(NATIVE_TRACES,evidence['registrations'],strict=True):
        trace=json.loads((OUT/(trace_name+'.json')).read_text('utf-8'))
        assert trace['image_sha256']==evidence['image_sha256']
        instructions=[]
        for ins in trace['traces'][0]['instructions']:
            if ins['rva']==registration['binder_rva']:
                break
            instructions.append(dict(rva=hex(ins['rva']),bytes=ins['bytes']))
        assert len(instructions)>=4 and instructions[0]['rva']==hex(registration['registration_rva'])
        row=dict(name=registration['name'], value=registration['value'],
                 registration_rva=hex(registration['registration_rva']), string_rva=hex(registration['string_rva']),
                 binder_rva=hex(registration['binder_rva']), return_rva=hex(registration['continuation_rva']),
                 instruction_segments=instructions)
        table['constants']=[entry for entry in table['constants'] if entry['name']!=row['name']]+[row]
    table['constants'].sort(key=lambda row:row['name'])
    table['unresolved']=[row for row in table['unresolved'] if row['name'] not in verified]
    table['recovered_count']=len(table['constants'])
    table['unresolved_count']=len(table['unresolved'])
    write_preview(DATA,json.dumps(table,indent=2)+'\n')

    generator=original[GENERATOR]
    start=generator.index('    # DERIVED:')
    end=generator.index('    names = pool(',start)
    generator=generator[:start]+generator[end:]
    generator=generator.replace(' RECOVERED native values, 7 DERIVED/PLACEHOLDER (',' RECOVERED native values (')
    write_preview(GENERATOR,generator)
    (PREVIEW/INCLUDE).parent.mkdir(parents=True,exist_ok=True)
    subprocess.run([sys.executable,'-B',str(PREVIEW/GENERATOR),str(exe),str(PREVIEW/INCLUDE)],check=True)

    old=parse_include(original[INCLUDE])
    new=parse_include((PREVIEW/INCLUDE).read_text('utf-8'))
    assert old.keys()==new.keys(), 'Unexpected constant names changed'
    assert all(new[name]==value for name,value in verified.items())
    assert all(old[name]==new[name] for name in old if name not in verified)

    diff=[]
    for path,before in original.items():
        assert (ROOT/path).read_text('utf-8')==before, f'Shared source changed during preview: {path}'
        diff.extend(difflib.unified_diff(before.splitlines(keepends=True),
            (PREVIEW/path).read_text('utf-8').splitlines(keepends=True),
            fromfile='a/'+path.as_posix(),tofile='b/'+path.as_posix()))
    (OUT/'tutorial_constants.patch').write_text(''.join(diff),encoding='utf-8',newline='\n')
    print(f"Verified {len(verified)} native values in generated include, {sum(old[name]!=new[name] for name in old)} value changes")

if __name__=='__main__':
    main()
