"""Decode 2D7A20, the per-skill target / selection radius switch, statically from its tables.

2D7A20(int skill): index = skill - 0x14; if index > 0x1A -> default 5000.0 (2D7D63, constant 0x139FEC4);
case = byte [0x2D7DA0 + index]; destination = dword [0x2D7D78 + 4*case]. Each destination loads one float from
PlayerBasicParam (game params 2B7B50 -> +0x16C) and returns it in ST0. The field names come from the reader's
registration list (offset pushed before its name; see FINDINGS 4), read from the image here, not assumed.

Output: output/skill_radius.json (skill id, skill kind name from the rebuild's id table, field offset, field name)."""
import json, re, struct
from pathlib import Path
import img

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def field_names():
    """Offset -> name pairs from the PlayerBasicParam reader: `add reg, OFF` ... `push NAME` within one entry."""
    names = {}
    im = img.image()
    start, end = 0x87A000, 0x87F000
    prev_off = None
    for at, m, o in img.dis(start, 0):
        pass
    at = start
    while at < end:
        ins = im.instruction(at)
        if ins is None:
            at += 1
            prev_off = None
            continue
        if ins.mnemonic == 'add' and re.fullmatch(r'e[a-d]x, 0x[0-9a-f]+', ins.op_str):
            prev_off = int(ins.op_str.split(', ')[1], 16)
        elif ins.mnemonic == 'push' and ins.op_str.startswith('0x1') and prev_off is not None:
            try:
                s = img.cstring(int(ins.op_str, 16) - im.base, 80)
                if s.endswith('_') and s.isascii():
                    names.setdefault(prev_off, s)
            except Exception:
                pass
            prev_off = None
        at += ins.size
    return names


def skill_ids():
    text = (ROOT / 'src/runtime/game_mission.cpp').read_text('utf-8')
    return {int(a): b for a, b in re.findall(r'\{(\d+), "(SKILL_[A-Z0-9_]+)"\}', text)}


def main():
    im = img.image()
    names = field_names()
    ids = skill_ids()
    default = struct.unpack('<f', im.read(0x139FEC4, 4))[0]
    rows = []
    for index in range(0x1B):
        case = im.read(0x2D7DA0 + index, 1)[0]
        dest = struct.unpack('<I', im.read(0x2D7D78 + 4 * case, 4))[0] - im.base
        off = None
        for a, mnem, ops in img.dis(dest, 16):
            mm = re.search(r'movss xmm0, dword ptr \[eax \+ (0x[0-9a-f]+)\]', f'{mnem} {ops}')
            if mm:
                off = int(mm.group(1), 16)
                break
            if mnem in ('ret', 'jmp') and a != dest:
                break
        skill = 0x14 + index
        rows.append(dict(skill_id=skill, skill_kind=ids.get(skill), case=case, destination=f'{dest:08X}',
                         field_offset=None if off is None else f'+{off:#x}',
                         field=None if off is None else names.get(off),
                         result='default 5000.0' if dest == 0x2D7D63 else None))
    out = HERE / 'output' / 'skill_radius.json'
    out.write_text(json.dumps({'image_sha256': im.sha256, 'function': '002D7A20', 'default': default,
                               'byte_table': '002D7DA0', 'jump_table': '002D7D78', 'rows': rows}, indent=1) + '\n', 'utf-8')
    for r in rows:
        print(r['skill_id'], (r['skill_kind'] or '?').ljust(30), r['field_offset'], r['field'] or r['result'])
    print('default', default, '->', out)


if __name__ == '__main__':
    main()
