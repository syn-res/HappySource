"""S0: list PE sections/imports and middleware identifiers in shipped binaries (read-only)."""
import math, re, struct, sys, collections, json
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
PATTERNS = ["Squirrel", "Scaleform", "GFx", "XACT", "XAudio", "Direct3D", "d3dx9", "Havok", "PhysX", "Bullet",
            "Bink", "CRIWARE", "CRI ", "FMOD", "Wwise", "zlib", "libpng", "jpeg", "Lua", "Steam", "steam_api",
            "Xbox", "XNA", "DirectInput", "XInput", "Toylogic", "Copyright", "Version", "PhyreEngine", "Gamebryo",
            "boost", "curl", "OpenSSL", "Discord", "Blowfish", "SHA256", "Microsoft Visual C", ".pdb", "ZRES", "BFBR", "BRES"]

def pe(path):
    b = path.read_bytes()
    o = struct.unpack_from("<I", b, 0x3c)[0]
    nsec = struct.unpack_from("<H", b, o + 6)[0]; optsz = struct.unpack_from("<H", b, o + 20)[0]
    ts = struct.unpack_from("<I", b, o + 8)[0]
    sec_off = o + 24 + optsz; secs = []
    for i in range(nsec):
        s = b[sec_off + 40*i: sec_off + 40*i + 40]
        name = s[:8].rstrip(b"\0").decode("latin1"); vsz, va, rsz, rptr = struct.unpack_from("<IIII", s, 8)
        chunk = b[rptr:rptr+rsz]; c = collections.Counter(chunk)
        ent = -sum(v/len(chunk)*math.log2(v/len(chunk)) for v in c.values()) if chunk else 0
        secs.append({"name": name, "va": hex(va), "raw": rsz, "entropy": round(ent, 2)})
    # imports
    magic = struct.unpack_from("<H", b, o + 24)[0]; dd = o + 24 + (96 if magic == 0x10b else 112)
    imp_rva = struct.unpack_from("<I", b, dd + 8)[0]
    def rva2off(r):
        for i in range(nsec):
            s = b[sec_off + 40*i: sec_off + 40*i + 40]; vsz, va, rsz, rptr = struct.unpack_from("<IIII", s, 8)
            if va <= r < va + max(vsz, rsz): return r - va + rptr
    dlls = []
    off = rva2off(imp_rva) if imp_rva else None
    while off:
        d = struct.unpack_from("<IIIII", b, off)
        if not any(d): break
        no = rva2off(d[3]); dlls.append(b[no:b.index(b"\0", no)].decode("latin1")); off += 20
    strs = [m.group().decode("latin1") for m in re.finditer(rb"[\x20-\x7e]{6,}", b)]
    hits = {p: sorted({s[:120] for s in strs if p.lower() in s.lower()})[:12] for p in PATTERNS}
    return {"timestamp": ts, "sections": secs, "imports": dlls, "hits": {k: v for k, v in hits.items() if v}}

out = {}
for n in sys.argv[1:]:
    out[n] = pe(ROOT / n)
(ROOT / "work/claude/binary_survey.json").write_text(json.dumps(out, indent=1))
print(json.dumps(out, indent=1)[:12000])
