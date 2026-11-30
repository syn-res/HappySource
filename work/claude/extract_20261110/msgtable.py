"""Parse the message-dispatch table builder (linear code from 1C000): each entry is four key-getter calls, a map
insert (395F0) and 'mov [eax], trampoline'. Prints key getters -> trampoline -> handler the trampoline calls."""
import sys, re
sys.path[:0] = [r'work/codex/unpack/deps', str(__import__('pathlib').Path(__file__).parent)]
import lin, capstone
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
def handler(tr):
    for i in md.disasm(lin.read(tr, 0x20), 0x10000000 + tr):
        if i.mnemonic == 'call': return i.op_str
    return '?'
start, end = int(sys.argv[1], 16), int(sys.argv[2], 16)
calls, rows = [], []
for i in md.disasm(lin.read(start, end - start), 0x10000000 + start):
    if i.mnemonic == 'call': calls.append(i.op_str)
    m = re.fullmatch(r'dword ptr \[eax\], (0x1[0-9a-f]+)', i.op_str)
    if i.mnemonic == 'mov' and m:
        tr = int(m.group(1), 16) - 0x10000000
        keys = [c for c in calls if c not in ('0x100395f0',)][-4:]
        print(f"{i.address-0x10000000:07x} keys {keys} -> tramp {tr:07x} -> {handler(tr)}")
        calls = []
