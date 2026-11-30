"""Reproduce read-only script-native and HP evidence from the analysis PE."""
from pathlib import Path
import hashlib
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
import pe_trace as p

lines = [
    f"Image SHA256: {hashlib.sha256(p.blob).hexdigest()}",
    f"Image base: {p.BASE:#x}",
    "All addresses below are RVAs. Only the named function's reachable instructions are evidence;",
    "linear disassembly after a ret or branch may include unrelated or obfuscated bytes.",
]
for address, size in [
    (0x312FCC, 20),  # scr_GetRecordTotalHealCount -> 4F6320
    (0x4F6320, 0x39),
    (0x6EE590, 0x4D),
    (0x6EE520, 0x70),
    (0xCAA665, 20),  # scr_BotPlayerSetLifeRate -> 4F3050
    (0x4F3050, 0x99),
    (0x6942E0, 0x83),
    (0x2E99AB2, 20), # scr_BotPlayerSetVoiceReactionNextHeal -> 4F3A30
    (0x4F3A30, 0x16B),
]:
    lines.append(f"\n## {address:#x}")
    lines.extend(p.dis(address, size))

for imm in (211, 230):
    needle = b"\x68" + imm.to_bytes(4, "little")
    lines.append(f"\n## PUSH {imm} candidate sites (alignment needs manual validation)")
    for lo, hi in p.exec_ranges():
        pos = p.blob.find(needle, lo, hi)
        while pos >= 0:
            lines.extend(p.dis(p.rva(pos), 80))
            pos = p.blob.find(needle, pos + 1, hi)

(HERE / "script_record_evidence.txt").write_text("\n".join(lines) + "\n", "utf-8")
print(f"Saved {len(lines)} lines of native evidence")
