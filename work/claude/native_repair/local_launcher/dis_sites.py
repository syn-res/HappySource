"""Read only: disassemble the canonical analysis image before given RVAs, naming IAT imports.
  <codex python> -B dis_sites.py <rva> [<rva> ...] [--back N]"""
import sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'work/codex/unpack/deps'))
import capstone, pefile

args = [a for a in sys.argv[1:] if not a.startswith('--')]
back = int(sys.argv[sys.argv.index('--back') + 1], 0) if '--back' in sys.argv else 0x90
if '--back' in sys.argv:
    args.remove(sys.argv[sys.argv.index('--back') + 1])
pe = pefile.PE(str(ROOT / 'work/codex/unpack/HappyWars.analysis.pe'), fast_load=True)
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
iat = {}
for d in pe.DIRECTORY_ENTRY_IMPORT:
    for i in d.imports:
        iat[i.address] = d.dll.decode() + '!' + (i.name.decode() if i.name else f'#{i.ordinal}')
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
base = pe.OPTIONAL_HEADER.ImageBase
for a in args:
    site = int(a, 0)
    start = site - back
    code = pe.get_data(start, back + 0x30)
    best = None
    for off in range(0, 24):
        ins = list(md.disasm(code[off:], base + start + off))
        if any(i.address == base + site for i in ins):
            best = ins; break
    print(f'--- rva {site:#x}')
    for i in best or []:
        extra = ''
        for tok in i.op_str.replace('[', ' ').replace(']', ' ').replace(',', ' ').split():
            try:
                v = int(tok, 16)
                if v in iat: extra = '  ; ' + iat[v]
                elif base <= v < base + 0x3400000 and i.mnemonic in ('call', 'jmp'): extra = f'  ; rva {v - base:#x}'
            except ValueError:
                pass
        print(f'  {i.address - base:#08x}: {i.mnemonic} {i.op_str}{extra}')

if '--forward' in sys.argv:
    for a in args:
        site = int(a, 0)
        print(f'=== forward from {site:#x}; bytes before: {pe.get_data(site - 32, 32).hex()}')
        for n, i in enumerate(md.disasm(pe.get_data(site, 0x80), base + site)):
            if n > 24: break
            extra = ''
            for tok in i.op_str.replace('[', ' ').replace(']', ' ').replace(',', ' ').split():
                try:
                    v = int(tok, 16)
                    if v in iat: extra = '  ; ' + iat[v]
                    elif base <= v < base + 0x3400000: extra = f'  ; rva {v - base:#x}'
                except ValueError:
                    pass
            print(f'  {i.address - base:#08x}: {i.mnemonic} {i.op_str}{extra}')
