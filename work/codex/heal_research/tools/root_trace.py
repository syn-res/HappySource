"""Reproduce selected helper dispatches; all PE input reads are read-only."""
import json
import struct
import pe_trace as p

out = [f"Image SHA256: {p.hashlib.sha256(p.blob).hexdigest()}", f"Image base: {p.BASE:#x}"]
for name, first, last, index_table, target_table in [
    ("cast_time", 0x14, 0x36, 0x686EC4, 0x686E7C),
    ("cast_end", 0x18, 0x36, 0x6B2AE4, 0x6B2AD0),
    ("selection_radius", 0x14, 0x2e, 0x2d7da0, 0x2d7d78),
    ("message_owner", 9, 0x37, 0x2b32bc, 0x2b3288),
    ("message_recipient", 6, 0x3f, 0x2b507c, 0x2b500c),
    ("target_eligibility", 0x1f, 0x2e, 0x6c893c, 0x6c8928),
]:
    out.append(f"## {name}")
    for skill in range(first, last + 1):
        index = p.blob[p.off(index_table) + skill - first]
        dest = struct.unpack_from("<I", p.blob, p.off(target_table) + index * 4)[0]
        out.append(f"input {skill:#x}: index {index:#x}, RVA {dest-p.BASE:#x}")
    out.append("")

for address, size in [(0x685A30, 64), (0x2B7B50, 70), (0x2D7A70, 180)]:
    out.extend(p.dis(address, size))

target = p.ROOT / "work/codex/heal_research/dispatch_tables.txt"
target.write_text("\n".join(out) + "\n", "utf-8")
print(target)
