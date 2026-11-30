"""Script native registrations: `push NAME; push FUNC; push RET; jmp REGISTER` (seen for scr_BotPlayerSetActionMode at
E3C43E -> FUNC 4F2610, and earlier scr_PlayerSetForceRespawnPosition at 2B3713D -> 4F1960). For every `scr_` name
string referenced by such a `push NAME` site, read the pushed FUNC and classify its first instructions:
empty (`push ebp; mov ebp,esp; pop ebp; ret`), constant return, or body. Output: output/script_natives.json."""
import json, re, struct
from pathlib import Path
import img

HERE = Path(__file__).resolve().parent


def classify(func):
    ops = [(m, o) for _, m, o in img.dis(func, 8)]
    if ops[:4] == [('push', 'ebp'), ('mov', 'ebp, esp'), ('pop', 'ebp'), ('ret', '')]:
        return 'empty'
    if ops and ops[0][0] == 'jmp':
        return 'protected'
    for i, (m, o) in enumerate(ops):
        if m == 'ret':
            return 'short:' + '; '.join(f'{a} {b}'.strip() for a, b in ops[:i + 1])
    return 'body'


def main():
    im = img.image()
    rows = []
    for m in re.finditer(rb'scr_[A-Za-z0-9_]+\0', im.data):
        off = m.start()
        sec = next((s for s in im.sections if s.PointerToRawData <= off < s.PointerToRawData + s.SizeOfRawData), None)
        if sec is None or not sec.Name.startswith(b'.rdata'):
            continue
        rva = sec.VirtualAddress + off - sec.PointerToRawData
        name = m.group(0)[:-1].decode()
        for site in img.xref(rva + im.base):
            # the reference is the imm32 of `push NAME` (68 imm32): instruction starts one byte earlier
            start = site - 1
            if im.read(start, 1) != b'\x68':
                continue
            nxt = start + 5
            if im.read(nxt, 1) != b'\x68':
                rows.append(dict(name=name, site=f'{start:08X}', func=None, kind='unrecognised'))
                continue
            func = struct.unpack('<I', im.read(nxt + 1, 4))[0] - im.base
            try:
                kind = classify(func) if im.executable(func) else 'not code'
            except Exception as e:
                kind = f'error {e}'
            rows.append(dict(name=name, site=f'{start:08X}', func=f'{func:08X}', kind=kind))
    out = HERE / 'output' / 'script_natives.json'
    out.write_text(json.dumps({'image_sha256': im.sha256, 'count': len(rows), 'natives': rows}, indent=1) + '\n', 'utf-8')
    empty = [r for r in rows if r['kind'] == 'empty']
    print(len(rows), 'registrations;', len(empty), 'bound to an empty function')
    for r in empty:
        print('  EMPTY', r['name'], r['func'])
    print('->', out)


if __name__ == '__main__':
    main()
