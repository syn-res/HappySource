"""Inventory of the action `command::*` classes: name string, the vtable laid out before it, and its slots.

The image keeps each command's class-name string right after an 8-slot primary vtable (observed for
command::RemoteRepeat: vtable 139D798, name 139D7D8; Codex docs/TUTORIAL_NATIVE_FOLLOWUP_2026-11-08.md #7).
This script lists every `command::` name and the 8 dwords 0x40 bytes before it, so slots can be compared
across classes. It is an inventory: which slot is "execute" is decided only by tracing, not by this layout.
"""
import json, re
from pathlib import Path
import img

HERE = Path(__file__).resolve().parent


def main():
    im = img.image()
    rows = []
    for m in re.finditer(rb'command::[A-Za-z0-9_]+\0', im.data):
        off = m.start()
        name = m.group(0)[:-1].decode()
        rva = None
        for s in im.sections:
            if s.PointerToRawData <= off < s.PointerToRawData + s.SizeOfRawData:
                rva = s.VirtualAddress + off - s.PointerToRawData
        if rva is None:
            continue
        slots = [img.dword(rva - 0x40 + 4 * i) for i in range(16)]
        rows.append({'name': name, 'name_rva': f'{rva:08X}',
                     'dwords_before': [f'{v - im.base:08X}' if v >= im.base else f'raw:{v:08X}' for v in slots]})
    out = HERE / 'output' / 'command_classes.json'
    out.write_text(json.dumps({'image_sha256': im.sha256, 'count': len(rows), 'classes': rows}, indent=1) + '\n', 'utf-8')
    for r in rows:
        print(r['name_rva'], r['name'], ' '.join(r['dwords_before'][8:16]))
    print(len(rows), 'classes ->', out)


if __name__ == '__main__':
    main()
