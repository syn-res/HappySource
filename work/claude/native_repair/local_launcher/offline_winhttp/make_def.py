"""Write winhttp.def for the offline stub: every named export of the given (SysWOW64) winhttp.dll forwarded to
winhttp_sys.<name>, except WinHttpConnect / WinHttpSendRequest, which map to the stub's Offline_* functions.
  <codex python> -B make_def.py C:/Windows/SysWOW64/winhttp.dll winhttp.def"""
import sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[5]
sys.path.insert(0, str(ROOT / 'work/codex/unpack/deps'))
import pefile

pe = pefile.PE(sys.argv[1], fast_load=True)
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXPORT']])
override = {'WinHttpConnect': 'Offline_WinHttpConnect', 'WinHttpSendRequest': 'Offline_WinHttpSendRequest'}
lines = ['LIBRARY winhttp', 'EXPORTS']
n = 0
for e in pe.DIRECTORY_ENTRY_EXPORT.symbols:
    if not e.name:
        continue
    name = e.name.decode()
    lines.append(f'    {name}={override[name]} @{e.ordinal}' if name in override else f'    {name}=winhttp_sys.{name} @{e.ordinal}')
    n += 1
Path(sys.argv[2]).write_text('\n'.join(lines) + '\n', encoding='ascii')
print(f'{n} exports, overrides: {sorted(override)}')
