"""List ASCII strings in the analysis image matching regexes, with RVA. usage: strs.py REGEX..."""
import re, sys
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
pats = [re.compile(a.encode(), re.I) for a in sys.argv[1:]]
for s in pe.sections:
    d = s.get_data()
    for m in re.finditer(rb'[\x20-\x7e]{3,200}', d):
        if any(p.search(m.group()) for p in pats):
            print(f"{s.VirtualAddress + m.start():07x} {m.group().decode()}")
