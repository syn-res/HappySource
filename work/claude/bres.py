"""BRES chunk-tree parser and byte-exact rebuilder (Claude R4 prototype).

Layout: each chunk is tag[4] + u32le size; bit 31 of size marks a container
whose payload is a sequence of child chunks. Leaves keep their raw payload, so
unknown tags and bytes survive a rebuild unchanged.
"""
from __future__ import annotations

from dataclasses import dataclass
import struct

CONTAINER = 0x80000000


class BresError(ValueError):
    pass


@dataclass
class Chunk:
    tag: bytes
    data: bytes = b""                      # leaf payload
    children: list["Chunk"] | None = None  # container payload

    @property
    def is_container(self) -> bool:
        return self.children is not None

    def find(self, tag: bytes) -> list["Chunk"]:
        return [c for c in self.children or [] if c.tag == tag]

    def prop(self, key: str) -> bytes | None:
        """Value of the first PS/PI child whose NUL-terminated key matches."""
        for c in self.children or []:
            if c.tag in (b"PS  ", b"PI  "):
                k, _, v = c.data.partition(b"\0")
                if k.decode("ascii", "replace") == key:
                    return v
        return None


def parse_chunks(buf: bytes, off: int, end: int) -> list[Chunk]:
    out = []
    while off < end:
        if end - off < 8:
            raise BresError(f"{end - off} trailing bytes at {off}")
        tag = buf[off:off + 4]
        raw = struct.unpack_from("<I", buf, off + 4)[0]
        size = raw & ~CONTAINER
        body_end = off + 8 + size
        if body_end > end:
            raise BresError(f"chunk {tag!r} at {off} overruns parent ({body_end} > {end})")
        if raw & CONTAINER:
            out.append(Chunk(tag, children=parse_chunks(buf, off + 8, body_end)))
        else:
            out.append(Chunk(tag, data=buf[off + 8:body_end]))
        off = body_end
    return out


def parse(buf: bytes) -> Chunk:
    roots = parse_chunks(buf, 0, len(buf))
    if len(roots) != 1 or roots[0].tag != b"BRES" or not roots[0].is_container:
        raise BresError("expected a single BRES container at the root")
    return roots[0]


def build(chunk: Chunk) -> bytes:
    if chunk.is_container:
        body = b"".join(build(c) for c in chunk.children)
        return chunk.tag + struct.pack("<I", len(body) | CONTAINER) + body
    return chunk.tag + struct.pack("<I", len(chunk.data)) + chunk.data


def ps_value(v: bytes) -> str:
    """Decode a PS value: NUL-terminated, zero-padded to a 4-byte boundary."""
    return v.split(b"\0", 1)[0].decode("cp932", "replace")


def pi_value(v: bytes) -> int:
    return struct.unpack_from("<i", v)[0]


def files(root: Chunk):
    """Yield (name, cmd, size_prop, FILE chunk, FB payload) for each ASET/FILE."""
    for aset in root.find(b"ASET"):
        for f in aset.find(b"FILE"):
            name, cmd, size = f.prop("name"), f.prop("cmd"), f.prop("size")
            fb = f.find(b"FB  ")
            yield (ps_value(name) if name is not None else None,
                   ps_value(cmd) if cmd is not None else None,
                   pi_value(size) if size is not None else None,
                   f, fb[0].data if len(fb) == 1 else None)
