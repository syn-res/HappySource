"""Read-only PE/string evidence for movement units and native player behavior."""
from pathlib import Path
import hashlib
import json
import re
import struct

ROOT = Path(__file__).resolve().parents[3]
OUT = Path(__file__).resolve().parent
blob = (ROOT / "HappyWars.exe").read_bytes()
pe = struct.unpack_from("<I", blob, 0x3c)[0]
sections_count = struct.unpack_from("<H", blob, pe + 6)[0]
optional_size = struct.unpack_from("<H", blob, pe + 20)[0]
base = struct.unpack_from("<I", blob, pe + 24 + 28)[0]
section_base = pe + 24 + optional_size
sections = []
for i in range(sections_count):
    off = section_base + i * 40
    name = blob[off:off+8].rstrip(b"\0").decode("ascii", "replace")
    virtual_size, rva, raw_size, raw = struct.unpack_from("<IIII", blob, off + 8)
    sections.append(dict(name=name, rva=rva, virtual_size=virtual_size,
                         raw_size=raw_size, raw_offset=raw))


def va_at(offset):
    for section in sections:
        if section["raw_offset"] <= offset < section["raw_offset"] + section["raw_size"]:
            return base + section["rva"] + offset - section["raw_offset"]
    return None


needles = [
    b"MoveSpeed", b"TotalMoveSpeed", b"guardSpeedRate_", b"turnSpeed_",
    b"fallDieY_", b"fallDistance_", b"rocketmanAntigravityRate_",
    b"Jump", b"jump", b"gravity", b"Gravity", b"cm/s", b"m/s",
    b"PlayerBasicParam", b"StPlayer", b"StFall", b"StRun", b"StWalk",
    b"PLAYER_JUMP", b"ACTION_JUMP", b"SetMove", b"SetSpeed",
]
hits = []
for needle in needles:
    for match in re.finditer(re.escape(needle), blob):
        offset = match.start()
        left = blob.rfind(b"\0", max(0, offset-160), offset) + 1
        right = blob.find(b"\0", offset, min(len(blob), offset+280))
        if right < 0:
            right = offset + 100
        va = va_at(left)
        pointers = []
        if va is not None:
            pointer = struct.pack("<I", va)
            pointers = [m.start() for m in re.finditer(re.escape(pointer), blob)]
        hits.append(dict(needle=needle.decode(), offset=offset,
                         string_offset=left, va=va,
                         string=blob[left:right].decode("cp932", "replace"),
                         direct_pointer_offsets=pointers))

result = dict(
    binary="HappyWars.exe", sha256=hashlib.sha256(blob).hexdigest(),
    image_base=base, sections=sections, hits=hits,
    limitations="String and pointer presence only; not a recovered native call graph or proof of field units/scaling. No process launched or binary modified.",
)
(OUT / "native_evidence.json").write_text(json.dumps(result, ensure_ascii=False, indent=2)+"\n", "utf-8")
lines = []
for hit in hits:
    lines.append(f"{hit['needle']} @ file 0x{hit['offset']:x} / VA {hex(hit['va']) if hit['va'] else '?'}: {hit['string']}")
(OUT / "native_strings.txt").write_text("\n".join(lines)+"\n", "utf-8")
print(f"Recorded {len(hits)} native string matches and PE mapping")
for hit in hits:
    if hit["needle"] in ("cm/s", "m/s", "StFall", "StRun", "StWalk", "SetMove", "SetSpeed"):
        print(hex(hit["offset"]), hit["string"])
