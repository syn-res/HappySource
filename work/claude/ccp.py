"""Reference parser for .ccp collision meshes.

Chunks: tag[4] + u32 size (size includes the 8-byte header).
  CCP  header: total size, piece count?
  then per piece: CCH (counts), CCB (bounds/planes), CCV (u32 + float3 vertices), CCI (u16 triangle list)
  CCH payload: u32 2, u32 0, u32 piece bytes, u32 0, u16 vertexCount, u16 12, u16 indexCount, u16 6, ...
"""
from __future__ import annotations

import struct


def parse(d: bytes) -> list[tuple[list[tuple[float, float, float]], list[int]]]:
    if d[:4] != b"CCP\0":
        raise ValueError("not a CCP file")
    total = struct.unpack_from("<I", d, 8)[0]
    if total != len(d):
        raise ValueError("CCP total size mismatch")
    off = struct.unpack_from("<I", d, 4)[0]
    pieces = []
    while off < len(d):
        tag, size = d[off:off + 4], struct.unpack_from("<I", d, off + 4)[0]
        if tag != b"CCH\0" or size != 40:
            raise ValueError(f"expected CCH at {off}")
        piece_bytes = struct.unpack_from("<I", d, off + 16)[0]
        vcount, vstride, icount, istride = struct.unpack_from("<4H", d, off + 24)
        if vstride != 12 or istride != 6 or icount % 3:
            raise ValueError(f"unexpected CCH strides at {off}")
        end = off + piece_bytes
        p = off + size
        verts, idx = None, None
        while p < end:
            t, s = d[p:p + 4], struct.unpack_from("<I", d, p + 4)[0]
            if t == b"CCV\0":
                if s != 12 + 12 * vcount:
                    raise ValueError(f"CCV size mismatch at {p}")
                verts = [struct.unpack_from("<3f", d, p + 12 + 12 * i) for i in range(vcount)]
            elif t == b"CCI\0":
                if s < 8 + 2 * icount:
                    raise ValueError(f"CCI too small at {p}")
                idx = list(struct.unpack_from(f"<{icount}H", d, p + 8))
            elif t != b"CCB\0":
                raise ValueError(f"unknown chunk {t!r} at {p}")
            p += s
        if p != end or verts is None or idx is None:
            raise ValueError(f"piece at {off} incomplete")
        if idx and max(idx) >= vcount:
            raise ValueError(f"index out of range at {off}")
        pieces.append((verts, idx))
        off = end
    return pieces
