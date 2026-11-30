"""Member-function trampolines of the reflection method table (pattern seen at 1BAFA0 -> 6AF990):

  push ebp; mov ebp,esp; mov eax,[ebp+14]; push eax; mov ecx,[ebp+10]; push ecx; mov edx,[ebp+C]; push edx;
  mov ecx,[ebp+8]; call TARGET; pop ebp; ret

Lists every such trampoline in .text with its target, and for each target whether its first 40 instructions read
the third argument's +8 float (`mov eax,[ebp+0x10]` then `movss xmm0,[eax+8]`), which is how 6AF990 / 6AFF70 pass
`[info+8]` to the AP drain 6AF880. Output: output/trampolines.json."""
import json, re
from pathlib import Path
import img

HERE = Path(__file__).resolve().parent
PAT = re.compile(rb'\x55\x8b\xec\x8b\x45\x14\x50\x8b\x4d\x10\x51\x8b\x55\x0c\x52\x8b\x4d\x08\xe8(....)\x5d\xc3', re.S)


def reads_info8(target):
    seen_arg3 = False
    for at, m, o in img.dis(target, 40):
        if m == 'mov' and o.endswith('dword ptr [ebp + 0x10]'):
            seen_arg3 = True
        if seen_arg3 and m == 'movss' and '+ 8]' in o:
            return at
        if m == 'ret':
            break
    return None


def main():
    im = img.image()
    s = im.code[0]
    raw = im.data[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
    rows = []
    for m in PAT.finditer(raw):
        at = s.VirtualAddress + m.start()
        rel = int.from_bytes(m.group(1), 'little', signed=True)
        target = (at + 0x13 + 4 + rel) & 0xffffffff
        rows.append(dict(trampoline=f'{at:08X}', target=f'{target:08X}', reads_info8=(lambda r: f'{r:08X}' if r else None)(reads_info8(target))))
    out = HERE / 'output' / 'trampolines.json'
    out.write_text(json.dumps({'image_sha256': im.sha256, 'count': len(rows), 'rows': rows}, indent=1) + '\n', 'utf-8')
    hits = [r for r in rows if r['reads_info8']]
    print(len(rows), 'trampolines;', len(hits), 'targets read [arg3+8]')
    for r in hits[:40]:
        print(r)


if __name__ == '__main__':
    main()
