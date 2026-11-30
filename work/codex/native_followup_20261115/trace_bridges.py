"""Static walk through explicitly inspected raw-backed protector bridges."""
from pathlib import Path
import json
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "work/codex/hud_recovery"))
import recover

spans = [(0x2469f04, 0x2469f10), (0x246e117, 0x246e11f), (0x15ea82b, 0x15ea837)]


class BridgeImage(recover.resolver.Image):
    def executable(self, rva):
        return super().executable(rva) or any(lo <= rva < hi for lo, hi in spans)


image = BridgeImage()
entry = int(sys.argv[1], 0)
label = sys.argv[2]
trace = recover.resolver.walk(image, entry, 2600, cfg=True)
report = dict(image_sha256=image.sha256, admitted_raw_spans=spans, traces=[trace])
(HERE / "output" / (label + ".json")).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
(HERE / "output" / (label + ".asm")).write_text(recover.resolver.render(report), encoding="utf-8")
print(label, trace["instruction_count"], trace.get("stops", []))
