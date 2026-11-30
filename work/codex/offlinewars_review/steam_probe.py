"""Read-only PE imports, exports and narrowly selected platform strings."""
from pathlib import Path
import hashlib
import json
import re
import struct

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[2]


class Pe:
    def __init__(self, path):
        self.path = path
        self.data = path.read_bytes()
        self.pe = self.u32(0x3c)
        assert self.data[:2] == b'MZ' and self.data[self.pe:self.pe+4] == b'PE\0\0'
        self.machine = self.u16(self.pe + 4)
        self.count = self.u16(self.pe + 6)
        self.timestamp = self.u32(self.pe + 8)
        self.opt = self.pe + 24
        self.magic = self.u16(self.opt)
        self.width = 8 if self.magic == 0x20b else 4
        self.directory = self.opt + (112 if self.width == 8 else 96)
        self.base = self.u64(self.opt + 24) if self.width == 8 else self.u32(self.opt + 28)
        table = self.opt + self.u16(self.pe + 20)
        self.sections = [struct.unpack_from('<IIII', self.data, table+i*40+8) for i in range(self.count)]

    def u16(self, offset): return struct.unpack_from('<H', self.data, offset)[0]
    def u32(self, offset): return struct.unpack_from('<I', self.data, offset)[0]
    def u64(self, offset): return struct.unpack_from('<Q', self.data, offset)[0]

    def offset(self, rva):
        for size, va, raw, pointer in self.sections:
            if va <= rva < va+raw:
                return pointer+rva-va
        if rva < self.u32(self.opt + 60): return rva
        raise ValueError(f'unmapped RVA {rva:x}')

    def cstring(self, rva):
        pos=self.offset(rva)
        return self.data[pos:self.data.index(b'\0', pos)].decode('ascii', errors='replace')

    def imports(self):
        rva=self.u32(self.directory+8)
        if not rva:return {}
        cursor=self.offset(rva)
        output={}
        while True:
            original, _, _, name, first=struct.unpack_from('<IIIII',self.data,cursor)
            if not name:break
            thunk=self.offset(original or first)
            entries=[]
            while True:
                value=self.u64(thunk) if self.width==8 else self.u32(thunk)
                if not value:break
                entries.append('#'+str(value&0xffff) if value & (1 << (8*self.width-1)) else self.cstring(value+2))
                thunk+=self.width
            output[self.cstring(name)]=entries
            cursor+=20
        return output

    def exports(self):
        rva,size=struct.unpack_from('<II',self.data,self.directory)
        if not rva:return []
        cursor=self.offset(rva)
        base, functions, names, funcs, name_ptrs, ords=struct.unpack_from('<IIIIII',self.data,cursor+16)
        result=[]
        for i in range(names):
            name=self.cstring(self.u32(self.offset(name_ptrs)+4*i))
            idx=self.u16(self.offset(ords)+2*i)
            target=self.u32(self.offset(funcs)+idx*4)
            result.append({'ordinal':base+idx,'name':name,'rva':hex(target),
                           'forwarder':self.cstring(target) if rva<=target<rva+size else None})
        return result

    def info(self):
        data=self.data
        version={}
        for key in ('CompanyName','FileDescription','FileVersion','ProductName','OriginalFilename'):
            needle=(key+'\0').encode('utf-16-le')
            pos=data.find(needle)
            if pos>=6:
                length, chars, kind=struct.unpack_from('<HHH',data,pos-6)
                value_pos=(pos+len(needle)+3)&~3
                if kind==1 and 0<chars<1024 and value_pos+chars*2<=len(data):
                    version[key]=data[value_pos:value_pos+chars*2].decode('utf-16-le',errors='replace').rstrip('\0')
        terms = (b'Goldberg', b'SmartSteam', b'SteamEmu', b'Valve Corporation',
                 b'You must be logged', b'Steam is not running', b'Steam must be running',
                 b'SteamUser', b'SteamClient', b'SteamFriends', b'SteamApps', b'SteamRemoteStorage')
        selected=[]
        for match in re.finditer(rb'[\x20-\x7e]{7,160}',data):
            value=match.group()
            if any(term.lower() in value.lower() for term in terms):
                # Interface labels and generic diagnostic strings only.
                if len(selected)<150:
                    selected.append({'file_offset':hex(match.start()),'text':value.decode('ascii')})
        return {'path':str(self.path.relative_to(PROJECT)), 'bytes':len(data),
                'sha256':hashlib.sha256(data).hexdigest(),'machine':hex(self.machine),
                'image_base':hex(self.base),'timestamp':self.timestamp,
                'version_metadata':version,'imports':self.imports(),'exports':self.exports(),'selected_strings':selected,
                'emulator_name_marker_offsets':{term.decode():hex(data.lower().find(term.lower()))
                    for term in (b'Goldberg',b'SmartSteam',b'SteamEmu') if data.lower().find(term.lower())>=0}}


def main():
    inputs = ['Steam.dll','steamclient.dll','steam_api.dll','tier0_s.dll','LauncherDll.dll','HappyWars.exe']
    output={name:Pe(HERE/'files'/name).info() for name in inputs}
    canonical=Pe(PROJECT/'work/codex/unpack/HappyWars.analysis.pe')
    required=canonical.imports()['steam_api.dll']
    available={r['name'] for r in output['steam_api.dll']['exports']}
    output['comparison']={
        'current_game_steam_imports':required,
        'missing_exports_in_archived_api':sorted(set(required)-available),
        'api_identical_to_current_root':output['steam_api.dll']['sha256']==hashlib.sha256((PROJECT/'steam_api.dll').read_bytes()).hexdigest(),
        'old_game_steam_imports':output['HappyWars.exe']['imports'].get('steam_api.dll',[]),
        'vstdlib_present_in_archive':any('vstdlib' in r['Path'].lower()
            for r in json.loads((HERE/'inventory.json').read_bytes()))}
    (HERE/'steam_review.json').write_text(json.dumps(output,indent=2)+'\n',encoding='utf8')
    for name in inputs:
        info=output[name]
        print(name,info['machine'],len(info['exports']), 'exports',list(info['imports']))
    print(output['comparison'])


if __name__=='__main__':main()
