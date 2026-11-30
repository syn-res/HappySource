"""Find a byte regex (Python bytes-regex syntax) in executable sections and print RVAs. usage: bytefind.py REGEX"""
import sys, re
sys.path[:0] = [r'work/codex/unpack/deps']
import pefile
pe = pefile.PE(r'work/codex/unpack/HappyWars.analysis.pe', fast_load=True)
pat = re.compile(eval("b'" + sys.argv[1] + "'"), re.S)
for s in pe.sections:
    if not s.Characteristics & 0x20000000: continue
    for m in pat.finditer(s.get_data()):
        print(f"{s.VirtualAddress + m.start():07x}")
