"""Survey XACT3 wave banks (XWB v46): entry counts, codecs, rates, sizes. Read-only."""
import struct
import sys
from collections import Counter
from pathlib import Path

CODECS = {0: "PCM", 1: "XMA", 2: "ADPCM", 3: "xWMA"}


def parse(path):
    d = path.read_bytes()
    sig, ver, hver = struct.unpack_from("<4sII", d, 0)
    assert sig == b"WBND", sig
    regions = [struct.unpack_from("<II", d, 12 + 8 * i) for i in range(5)]
    bank_off = regions[0][0]
    flags, count = struct.unpack_from("<II", d, bank_off)
    name = d[bank_off + 8:bank_off + 72].split(b"\0")[0].decode()
    meta_size, name_size, align, compact = struct.unpack_from("<IIII", d, bank_off + 72)
    meta_off = regions[1][0]
    entries = []
    for i in range(count):
        o = meta_off + i * meta_size
        flags_dur, fmt, play_off, play_len, loop_start, loop_len = struct.unpack_from("<IIIIII", d, o)
        tag = fmt & 3
        ch = (fmt >> 2) & 7
        rate = (fmt >> 5) & 0x3FFFF
        block = (fmt >> 23) & 0xFF
        bits = (fmt >> 31) & 1
        entries.append(dict(codec=CODECS[tag], ch=ch, rate=rate, block=block, bits16=bits, len=play_len,
                            dur=flags_dur >> 4, loop=loop_len))
    return dict(name=name, ver=ver, flags=flags, count=count, meta=meta_size, align=align, regions=regions,
                entries=entries)


for p in sorted(Path(sys.argv[1]).glob("*.xwb")):
    b = parse(p)
    c = Counter((e["codec"], e["ch"], e["rate"]) for e in b["entries"])
    print(f"{p.name}: bank={b['name']} v{b['ver']} flags={b['flags']:#x} entries={b['count']} meta={b['meta']} "
          f"align={b['align']} formats={dict(c)}")
    print("   first:", b["entries"][0])
