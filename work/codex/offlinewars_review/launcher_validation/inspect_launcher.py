"""Read-only PE and bounded disassembly inspection of supplied OfflineWars files."""
from pathlib import Path
import hashlib
import json
import sys

ROOT = Path(__file__).resolve().parents[4]
OUT = Path(__file__).resolve().parent
REVIEW = OUT.parent
sys.path.insert(0, str(ROOT / 'work/codex/unpack/deps'))
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

FILES = {
    'offline_launcher': REVIEW / 'files/LauncherDll.dll',
    'current_launcher': ROOT / 'LauncherDll.dll',
    'offline_game': REVIEW / 'files/HappyWars.exe',
    'original_game': ROOT / 'HappyWars.exe',
    'fixedbase_game': ROOT / 'work/claude/native_repair/candidates/HappyWars.fixedbase.exe',
    'offline_xinput': REVIEW / 'files/xinput1_3.dll',
    'offline_d3d9': REVIEW / 'files/d3d9.dll',
    'hwcii': REVIEW / 'files/hwcII.exe',
}
result = {}
md = Cs(CS_ARCH_X86, CS_MODE_32)
for label, path in FILES.items():
    raw = path.read_bytes()
    pe = pefile.PE(data=raw)
    exports = []
    for symbol in getattr(getattr(pe, 'DIRECTORY_ENTRY_EXPORT', None), 'symbols', []):
        exports.append({'name': symbol.name.decode('ascii', 'backslashreplace') if symbol.name else None,
                        'ordinal': symbol.ordinal, 'rva': hex(symbol.address),
                        'forwarder': symbol.forwarder.decode('ascii') if symbol.forwarder else None})
    imports = {}
    for module in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []):
        imports[module.dll.decode('ascii')] = [i.name.decode('ascii') if i.name else '#' + str(i.ordinal) for i in module.imports]
    row = {'path': str(path.relative_to(ROOT)), 'bytes': len(raw),
           'sha256': hashlib.sha256(raw).hexdigest(), 'machine': hex(pe.FILE_HEADER.Machine),
           'base': hex(pe.OPTIONAL_HEADER.ImageBase), 'image_size': hex(pe.OPTIONAL_HEADER.SizeOfImage),
           'entrypoint': hex(pe.OPTIONAL_HEADER.AddressOfEntryPoint), 'exports': exports, 'imports': imports,
           'clr_rva': hex(pe.OPTIONAL_HEADER.DATA_DIRECTORY[14].VirtualAddress)}
    if 'launcher' in label:
        row['steam_wrappers'] = {}
        for e in exports:
            if e['name'] and any(s in e['name'] for s in ['SteamAPI_Init','IsLoggedOn','GetSteamID','GetSteamAuthTicket','GetPersonaName','IsSteamRunning','RunCallbacks','CreateProcess']):
                rva = int(e['rva'],16)
                code=pe.get_data(rva,200)
                row['steam_wrappers'][e['name']] = [f'{i.address-pe.OPTIONAL_HEADER.ImageBase:08x}: {i.mnemonic} {i.op_str}' for i in md.disasm(code, pe.OPTIONAL_HEADER.ImageBase+rva)]
    result[label]=row
(OUT/'pe_inspection.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf8')
for label,row in result.items():
    print(label, row['sha256'], 'base',row['base'],'CLR',row['clr_rva'],'exports',len(row['exports']))
    if label=='offline_launcher':
        print('IMPORTS',json.dumps(row['imports']))
        for n,lines in row['steam_wrappers'].items():
            print(n)
            print('\n'.join(lines[:22]))
