"""Find code windows that read a set of struct displacements from the SAME base register (any mov / movss / cmp /
movzx with [reg+disp8 or disp32]). Scans every code section and `.reloc`, decoding linearly from each candidate byte
hit (Capstone; misdecodes are dropped by requiring the exact displacement in the operand).

  python -B fieldcluster.py 0x3c 0x40 0x44 [--window 0x200] [--need 3]
Output: matching windows on stdout and output/fieldcluster_<disps>.json."""
import json, re, struct, sys
from collections import defaultdict
from pathlib import Path
import img

HERE = Path(__file__).resolve().parent


def main():
    args = sys.argv[1:]
    window = int(args[args.index('--window') + 1], 0) if '--window' in args else 0x200
    need = int(args[args.index('--need') + 1], 0) if '--need' in args else 3
    disps = [int(a, 0) for a in args if a.startswith('0x') and (args.index(a) == 0 or args[args.index(a) - 1] not in ('--window', '--need'))]
    im = img.image()
    secs = im.code + [next(x for x in im.sections if x.Name.rstrip(b'\0') == b'.reloc')]
    pat = re.compile(r'\[(e[a-z]{2}) \+ (0x[0-9a-f]+)\]')
    hits = []
    for s in secs:
        raw = im.data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
        for d in disps:
            for needle in ({struct.pack('<b', d)} if d < 0x80 else set()) | {struct.pack('<I', d)}:
                start = 0
                while True:
                    i = raw.find(needle, start)
                    if i < 0:
                        break
                    start = i + 1
                    for back in range(2, 6):
                        p = i - back
                        if p < 0:
                            continue
                        ins = next(im.md.disasm(raw[p:p + 15], im.base + s.VirtualAddress + p, count=1), None)
                        if not ins or ins.mnemonic not in ('mov', 'movss', 'movzx', 'cmp', 'fld', 'push'):
                            continue
                        m = pat.search(ins.op_str)
                        if m and int(m.group(2), 16) == d and m.group(1) not in ('ebp', 'esp'):
                            hits.append((s.VirtualAddress + p, d, m.group(1), f'{ins.mnemonic} {ins.op_str}'))
    hits = sorted(set(hits))
    windows = []
    for i, (a, d, reg, text) in enumerate(hits):
        group = [h for h in hits[i:] if h[0] - a < window]
        by_reg = defaultdict(set)
        for h in group:
            by_reg[h[2]].add(h[1])
        for reg2, ds in by_reg.items():
            if len(ds) >= need and (not windows or a - windows[-1]['start'] >= window):
                windows.append(dict(start=a, register=reg2, disps=sorted(ds),
                                    lines=[f'{h[0]:08X} {h[3]}' for h in group if h[2] == reg2]))
    out = HERE / 'output' / ('fieldcluster_' + '_'.join(f'{d:x}' for d in disps) + '.json')
    out.write_text(json.dumps({'image_sha256': im.sha256, 'disps': disps, 'window': window, 'windows': windows}, indent=1) + '\n', 'utf-8')
    for w in windows:
        print(f"--- {w['start']:08X} [{w['register']}] {[hex(d) for d in w['disps']]}")
        for line in w['lines'][:8]:
            print('   ', line)
    print(len(windows), 'windows ->', out)


if __name__ == '__main__':
    main()
