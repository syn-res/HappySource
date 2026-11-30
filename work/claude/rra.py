"""Reference parser for .rra animation clips (and the shared 0x013290DD container).

Layout (little-endian, offsets below 0x20-relative unless noted):
  0x00 magic 0x013290DD, 0x04 header size 0x20, 0x08 clip count, 0x0C file size - 0x20? (see check)
  0x20 clip name[128]
  0xA0 track table offset, track count, key offset, (track count again), frame count, end offset
  track (160 bytes): joint name[128], then (first key, key count) for translation, rotation, scale
  key (20 bytes): frame u32, x, y, z, w floats (rotation keys are quaternions)
"""
from __future__ import annotations

import struct
from dataclasses import dataclass

MAGIC = 0x013290DD
BASE = 0x20


@dataclass
class Track:
    name: str
    channels: list[list[tuple[int, tuple[float, float, float, float]]]]  # T, R, S


@dataclass
class Clip:
    name: str
    frames: int
    tracks: list[Track]


def parse(d: bytes) -> Clip:
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    if u(0) != MAGIC or u(4) != 0x20 or u(8) != 1:
        raise ValueError("bad rra header")
    name = d[0x20:0xA0].split(b"\0", 1)[0].decode("ascii", "replace")
    toff, tcount, koff, tcount2, frames, end = struct.unpack_from("<6I", d, 0xA0)
    if tcount != tcount2 or BASE + end != len(d):
        raise ValueError("bad clip header")
    keys_at = BASE + koff
    nkeys = 0
    tracks = []
    for i in range(tcount):
        base = BASE + toff + 160 * i
        tname = d[base:base + 128].split(b"\0", 1)[0].decode("ascii", "replace")
        chans = []
        for c in range(3):
            first, count = struct.unpack_from("<2I", d, base + 128 + 8 * c)
            nkeys = max(nkeys, first + count)
            keys = []
            for k in range(first, first + count):
                frame, x, y, z, w = struct.unpack_from("<I4f", d, keys_at + 20 * k)
                keys.append((frame, (x, y, z, w)))
            if any(keys[j][0] >= keys[j + 1][0] for j in range(len(keys) - 1)):
                raise ValueError(f"{tname}: key frames not increasing")
            if keys and keys[-1][0] > frames:
                raise ValueError(f"{tname}: key beyond frame count")
            chans.append(keys)
        tracks.append(Track(tname, chans))
    if keys_at + 20 * nkeys > len(d):
        raise ValueError("keys overrun file")
    return Clip(name, frames, tracks)
