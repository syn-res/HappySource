"""Resolve XACT sound-bank cues (XSB format 43) to wave-bank tracks. Read-only prototype for src/runtime/audio.

Layout reference: MonoGame 3.8.1 Audio/Xact/SoundBank.cs, XactSound.cs, XactClip.cs (MS-PL), reimplemented.
Usage: python xsb_survey.py Data/audio [CUE...]
"""
import struct
import sys
from collections import Counter
from pathlib import Path


class R:
    def __init__(self, d, o=0):
        self.d, self.o = d, o

    def u8(self):
        v = self.d[self.o]; self.o += 1; return v

    def u16(self):
        v = struct.unpack_from("<H", self.d, self.o)[0]; self.o += 2; return v

    def i16(self):
        v = struct.unpack_from("<h", self.d, self.o)[0]; self.o += 2; return v

    def u32(self):
        v = struct.unpack_from("<I", self.d, self.o)[0]; self.o += 4; return v

    def skip(self, n):
        self.o += n


def sound(d, off):
    """-> (volume_byte, pitch, [(bank, track)], problems)"""
    r = R(d, off)
    flags = r.u8(); r.u16()  # category
    vol = r.u8(); pitch = r.i16(); r.u8(); r.u16()
    complex_ = flags & 1
    waves, problems = [], []
    nclips = 0
    if complex_:
        nclips = r.u8()
    else:
        track = r.u16(); bank = r.u8(); waves.append((bank, track))
    if flags & 0x0E:
        start = r.o; n = r.u16(); r.o = start + n
    if flags & 0x10:
        r.skip(7)
    for _ in range(nclips):
        r.u8(); clip_off = r.u32(); r.u16(); r.u16()
        c = R(d, clip_off)
        for _ in range(c.u8()):
            info = c.u32(); c.u16()
            ev = info & 0x1F
            if ev in (1, 4):
                c.u8(); c.u8(); track = c.u16(); bank = c.u8(); waves.append((bank, track))
                c.skip(5 if ev == 1 else 5 + 4 + 2 + 16 + 2)
            elif ev in (3, 6):
                c.u8(); c.u8(); c.skip(5)
                if ev == 6:
                    c.skip(4 + 2 + 16 + 2)
                n = c.u16(); c.u8(); c.skip(5)
                for _ in range(n):
                    track = c.u16(); bank = c.u8(); c.skip(2); waves.append((bank, track))
            elif ev == 8:
                c.skip(2 + 1 + 4 + 9)
            else:
                problems.append(f"event {ev}")
                break
    return vol, pitch, waves, problems


def parse_xsb(path):
    d = path.read_bytes()
    r = R(d)
    assert r.u32() == 0x4B424453
    r.u16(); fmt = r.u16(); r.u16(); r.u32(); r.u32(); r.u8()
    nsimple, ncomplex = r.u16(), r.u16(); r.u16(); r.u16()
    nbanks = r.u8(); r.u16(); name_len = r.u16(); r.u16()
    simple_off, complex_off, names_off = r.u32(), r.u32(), r.u32()
    r.u32(); r.u32(); r.u32()
    banks_off = r.u32()
    banks = [d[banks_off + 64 * i:banks_off + 64 * i + 64].split(b"\0")[0].decode() for i in range(nbanks)]
    names = d[names_off:names_off + name_len].split(b"\0")
    cues = {}
    r = R(d, simple_off)
    for i in range(nsimple):
        r.u8(); off = r.u32()
        cues[names[i].decode()] = [sound(d, off)]
    r = R(d, complex_off)
    for i in range(ncomplex):
        name = names[nsimple + i].decode()
        flags = r.u8()
        if (flags >> 2) & 1:
            off = r.u32(); r.u32()
            cues[name] = [sound(d, off)]
        else:
            var_off = r.u32(); r.u32()
            v = R(d, var_off)
            n = v.u16(); vflags = v.u16(); v.u8(); v.u16(); v.u8()
            kind = (vflags >> 3) & 7
            out = []
            for _ in range(n):
                if kind == 0:
                    track = v.u16(); bank = v.u8(); v.skip(2); out.append((0, 0, [(bank, track)], []))
                elif kind == 1:
                    off = v.u32(); v.skip(2); out.append(sound(d, off))
                elif kind == 3:
                    off = v.u32(); v.skip(12); out.append(sound(d, off))
                elif kind == 4:
                    track = v.u16(); bank = v.u8(); out.append((0, 0, [(bank, track)], []))
                else:
                    out.append((0, 0, [], [f"variation table {kind}"]))
            cues[name] = out
        r.skip(6)  # instance limit u8, fade in u16, fade out u16, instance flags u8
    return fmt, banks, cues


def main():
    root = Path(sys.argv[1])
    for p in sorted(root.glob("*.xsb")):
        fmt, banks, cues = parse_xsb(p)
        resolved = sum(1 for v in cues.values() if v and all(s[2] and not s[3] for s in v))
        probs = Counter(pr for v in cues.values() for s in v for pr in s[3])
        sample = list(cues.items())[:3]
        print(f"{p.name}: fmt {fmt} banks={banks} cues={len(cues)} resolved={resolved} problems={dict(probs)}")
        for k, v in sample:
            print("   ", k, v)
        for want in sys.argv[2:]:
            if want in cues:
                print("   ", want, cues[want])


if __name__ == "__main__":
    main()
