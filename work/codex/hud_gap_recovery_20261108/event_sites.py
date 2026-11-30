"""Find candidate event producers near direct native dispatch calls."""
import argparse
import json
import re
import struct

import recover

parser = argparse.ArgumentParser()
parser.add_argument('--dispatch', nargs='+', type=lambda value: int(value, 0), required=True)
parser.add_argument('--events', nargs='+', type=lambda value: int(value, 0), required=True)
parser.add_argument('--window', type=int, default=70)
parser.add_argument('--moves',action='store_true')
args = parser.parse_args()
image = recover.resolver.Image()
records = []
for section in image.code:
    base = section.VirtualAddress
    data = image.read(base, section.SizeOfRawData)
    for match in re.finditer(rb'\xe8', data):
        offset = match.start()
        if offset + 5 > len(data):
            continue
        rva = base + offset
        target = rva + 5 + struct.unpack_from('<i', data, offset+1)[0]
        if target not in args.dispatch:
            continue
        start = max(0, offset-args.window)
        for value in args.events:
            needle = b'\x68'+struct.pack('<i',value) if value > 127 else bytes([0x6a,value])
            pattern=re.escape(needle)
            if args.moves:
                pattern=rb'(?:[\xb8-\xbf]|\xc7[\x40-\x47].|\xc7[\x80-\x87].{4})'+re.escape(struct.pack('<i',value))
            for match_value in re.finditer(pattern,data[start:offset],re.S):
                records.append(dict(event=value, push_rva=base+start+match_value.start(),
                                    call_rva=rva, target_rva=target))
name='event_moves.json' if args.moves else 'event_sites.json'
(recover.HERE/'output'/name).write_text(json.dumps(dict(image_sha256=image.sha256,
    candidates=records),indent=2)+'\n','utf-8')
for row in records:
    print(f"event {row['event']:3}: candidate {row['push_rva']:#x} call {row['call_rva']:#x} -> {row['target_rva']:#x}")
