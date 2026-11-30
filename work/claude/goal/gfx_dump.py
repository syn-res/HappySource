"""Dump a .gfx effect as its node tree with every class's fields decoded (curves as key lists).
Read-only research for docs/GFX_FORMAT.md. Usage: python gfx_dump.py ef_Cdus02c.gfx [...]  (files in ./fx)"""
import struct
import sys
from pathlib import Path

NAMES = ["Generator", "Emitter", "Translate", "Rotate", "Scale", "Clip", "Normal", "VertexColor", "VertexColorTail",
         "RenderState", "TextureFile", "Material", "SpriteAnim", "TextureAnim", "SpriteSetting", "LineSetting",
         "ModelSetting"]
FX = Path(__file__).resolve().parent / "fx"


def parse(d):
    h = struct.unpack_from("<10I", d, 0)
    end = h[9]
    recs = {}
    off = 0x28
    while off + 12 <= end:
        size, typ, addr = struct.unpack_from("<3I", d, off)
        if size < 12 or off + size > end + 4:
            break
        recs[addr] = (off, min(size, end - off), typ)
        off += size
    return h, recs


def value(d, recs, addr):
    if addr not in recs:
        return None
    off, size, typ = recs[addr]
    if typ == 2 and size == 16:
        return ("int", struct.unpack_from("<i", d, off + 12)[0])
    if typ == 3 and size == 16:
        return ("float", round(struct.unpack_from("<f", d, off + 12)[0], 4))
    if typ == 1 and size % 2 == 0:
        return ("str", d[off + 12:off + size].decode("utf-16le", "replace").rstrip("\0"))
    if typ == 0 and size >= 24 and (size - 24) % 28 == 0:
        mode, v, n = struct.unpack_from("<IfI", d, off + 12)
        keys = [struct.unpack_from("<Iff", d, off + 24 + 28 * k) for k in range(n)]
        if not keys:
            return ("const", round(v, 4), mode)
        return ("curve", mode, round(v, 4), [(i, round(t, 2), round(x, 2)) for i, t, x in keys])
    if typ == 1 and size % 2 == 1:
        return ("str", d[off + 12:off + size].decode("utf-16le", "replace").rstrip("\0"))
    return ("?", typ, size)


def composite(d, recs, addr):
    off, size, typ = recs[addr]
    n = struct.unpack_from("<I", d, off + 12)[0]
    ptrs = struct.unpack_from("<%dI" % n, d, off + 16)
    return [value(d, recs, p) for p in ptrs]


def nodes(d, h, recs):
    tr = h[9] - 4  # the first node's leading int sits 4 bytes before header[9]
    out = []
    pos = tr
    while pos + 120 <= len(d):
        ints = struct.unpack_from("<5i", d, pos)
        name = d[pos + 20:pos + 52].decode("utf-16le", "replace").split("\0")[0]
        slots = struct.unpack_from("<17I", d, pos + 52)
        out.append((ints, name, slots))
        pos += 120
    return out


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    for fn in sys.argv[1:]:
        d = (FX / fn).read_bytes()
        h, recs = parse(d)
        print("==", fn)
        for ints, name, slots in nodes(d, h, recs):
            print("  node", ints, repr(name))
            for cls, a in enumerate(slots):
                if a and a in recs:
                    print("    %-15s" % NAMES[cls], composite(d, recs, a))


if __name__ == "__main__":
    main()
