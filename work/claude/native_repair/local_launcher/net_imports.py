"""Read only: network-related imports of the canonical image and of LauncherDll.dll files given as arguments."""
import sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'work/codex/unpack/deps'))
import pefile
for f in [str(ROOT / 'work/codex/unpack/HappyWars.analysis.pe')] + sys.argv[1:]:
    pe = pefile.PE(f, fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
    dlls = {d.dll.decode().lower(): [i.name.decode() if i.name else '#%d' % i.ordinal for i in d.imports] for d in pe.DIRECTORY_ENTRY_IMPORT}
    print(f, sorted(dlls))
    for k in dlls:
        if any(s in k for s in ('wininet', 'winhttp', 'ws2_32', 'wsock', 'urlmon', 'dnsapi')):
            print('  ', k, dlls[k][:40])
