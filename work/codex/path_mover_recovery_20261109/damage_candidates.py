"""Locate candidate comparisons for damage kind 47; reachability needs separate proof."""
import json
import re

import recover

image = recover.resolver.Image()
lo, hi = 0x600000, 0x720000
data = image.read(lo, hi - lo)
rows = []
for match in re.finditer(rb'\x2f(?:\x00\x00\x00)?', data):
    at = match.start()
    for start in range(max(0, at - 7), at):
        ins = next(image.md.disasm(data[start:start + 15], image.base + lo + start, 1), None)
        if ins and ins.mnemonic == 'cmp' and ins.op_str.endswith(', 0x2f') and ins.address + ins.size > lo + at + image.base:
            rows.append(dict(rva=ins.address - image.base, instruction=f'{ins.mnemonic} {ins.op_str}'))
            break
target = recover.HERE / 'output/damage_candidates.json'
target.write_text(json.dumps(dict(image_sha256=image.sha256, candidates=rows), indent=2) + '\n', 'utf-8')
for row in rows:
    print(hex(row['rva']), row['instruction'])
