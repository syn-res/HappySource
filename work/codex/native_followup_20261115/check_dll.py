"""Emulate bounded Fps60 callback instructions with recording service stubs."""
from pathlib import Path
import hashlib
import json
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "work/codex/hud_recovery"))
import recover
from native_checks import Machine
import pefile

image = recover.resolver.Image()
rows = []
versions = [
    (ROOT / "LauncherDll.dll", 0x296c0, 0x9dedc, 0x99dd8, 0x99de0, 0x9dee0),
    (Path("D:/HappyClone/Happy Wars/LauncherDll.dll"), 0x35090, 0x121094, 0x11a0f8, 0x11a100, 0x121098),
]
for path, entry, base_ptr, last_ptr, previous_ptr, callback_ptr in versions:
    raw = path.read_bytes()
    pe = pefile.PE(data=raw)
    m = Machine(image)
    # Only the bot-scheduler wrapper's bytes replace this range in the emulator's private memory.
    m.uc.mem_write(image.base + entry, pe.get_data(entry, 0x50))
    m.put(image.base + base_ptr, image.base)
    m.put(image.base + callback_ptr, image.base + 0x1000)
    for current_tick, last, previous, expected in ((101, 100, 99, True), (102, 100, 99, False),
                                                 (101, 101, 100, True), (101, -1, -1, True)):
        seen = []
        m.put(image.base + 0x17528f4, current_tick)
        m.put(image.base + last_ptr, last)
        m.put(image.base + previous_ptr, previous)
        m.stubs = {0x1000: lambda x: (seen.append(x.arg(0)), x.ret(0, 4))[1]}
        m.run(entry, args=[123], ecx=m.owner, allowed=[(entry, entry + 0x50)])
        assert bool(seen) == expected, (path, current_tick, last, previous, seen)
        rows.append(dict(dll_sha256=hashlib.sha256(raw).hexdigest(), entry_rva=hex(entry), tick=current_tick,
                         last=last, previous=previous, called_original=bool(seen)))
report = dict(passed=len(rows), cases=rows,
              scope="Isolated bot-scheduler wrappers only. The native scheduler is a recording stub.")
(HERE / "output/check_dll.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
print(len(rows), "bounded DLL callback cases passed")
