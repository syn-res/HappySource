"""Candidate instruction references to a field displacement, requiring follow-up tracing."""
from pathlib import Path
import json
import re
import struct
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "work/codex/hud_recovery"))
import recover
image = recover.resolver.Image()
field = int(sys.argv[1], 0)
rows = []
for section in image.code:
    data = section.get_data()
    for match in re.finditer(re.escape(struct.pack("<I", field)), data):
        at = section.VirtualAddress + match.start()
        for back in range(1, 7):
            start = at - back
            ins = next(image.md.disasm(image.read(start, 16), image.base + start, count=1), None)
            if not ins or start + ins.size < at + 4:
                continue
            if any(op.type == 3 and op.mem.disp == field and ins.reg_name(op.mem.base) not in ("esp", "ebp", "") for op in ins.operands):
                rows.append(dict(rva=hex(start), instruction=ins.mnemonic + " " + ins.op_str))
(HERE / "output" / f"member_{field:x}.json").write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")
for row in rows:
    if any(row["instruction"].startswith(op) for op in ("mov dword", "inc ", "add dword", "fld ", "movss ")):
        print(row)
