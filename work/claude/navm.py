"""Reference parser for .spd navigation meshes with the "navm" magic.

Layout: "navm", u32 version (1), u32 triangle count N, N x u32 record offsets (absolute).
Record: 32-byte header (zero in the corpus), triangle (3 x float3), u32 neighbor count k, k x int32 neighbor.
Negative neighbors are external links (54 in scloA; likely into the navi_<stage>.bres meshes).
"""
from __future__ import annotations

import struct


def parse(d: bytes) -> list[tuple[bytes, list[tuple[float, float, float]], list[int]]]:
    if d[:4] != b"navm":
        raise ValueError("not a navm file")
    version, n = struct.unpack_from("<2I", d, 4)
    if version != 1:
        raise ValueError(f"unexpected version {version}")
    offsets = struct.unpack_from(f"<{n}I", d, 12)
    if offsets and offsets[0] != 12 + 4 * n:
        raise ValueError("first record does not follow the offset table")
    tris = []
    for i, off in enumerate(offsets):
        header = d[off:off + 32]
        verts = [struct.unpack_from("<3f", d, off + 32 + 12 * j) for j in range(3)]
        k = struct.unpack_from("<I", d, off + 68)[0]
        nbrs = list(struct.unpack_from(f"<{k}i", d, off + 72))
        end = off + 72 + 4 * k
        expected_end = offsets[i + 1] if i + 1 < n else len(d)
        if k == 0 and d[end:end + 4] == b"\xff\xff\xff\xff":
            end += 4  # isolated triangles store one -1 sentinel instead of an empty list
        if end != expected_end:
            raise ValueError(f"record {i} size mismatch ({end} vs {expected_end})")
        if any(x >= n or x == i for x in nbrs if x >= 0):
            raise ValueError(f"record {i} has a bad neighbor")
        tris.append((header, verts, nbrs))
    return tris
