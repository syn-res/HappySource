"""Reference parser for Happy Wars .rrm models (Claude S1 prototype).

Layout (all little-endian, offsets in the mesh block are relative to MESH = u32@0x8c):
  0x00 magic 0x0132B421, 0x04 "ModelData"
  0x84 node table offset, 0x88 node count (224-byte nodes), 0x8c mesh block offset, 0x94 file size
  0xa0 magic, 0xa8 material offset (abs), 0xac skeleton/bone offset (abs, 0 if none),
       0xb0 index offset (abs), 0xb4 position offset (abs)
  mesh block: name[128]; +0x80 material rel, +0x84 material count, +0x88 bone palette rel,
       +0x8c bone count; +0x90 submesh table rel, +0x94 submesh count, +0x98 index rel,
       +0x9c index count; +0xa0 position rel, +0xa4 vertex count;
       +0xa8 stream table: weights(f32x4), bone ids(u8x4), normal(f32x3), tangent(f32x3),
       color(u8x4), uv0(f32x2), uv1(f32x2), 2 spare; +0xd4 end of vertex data (rel).
"""
from __future__ import annotations

from dataclasses import dataclass, field
import struct

MAGIC = 0x0132B421
SUBMESH_STRIDE = 0xE0   # [index, ?, index start, index count], palette, bounds
MATERIAL_STRIDE = 912   # name[128], texture[128], colours/params
STREAMS = [("weights", 16), ("bones", 4), ("normal", 12), ("tangent", 12),
           ("color", 4), ("uv0", 8), ("uv1", 8), ("spare0", 0), ("spare1", 0)]


class RrmError(ValueError):
    pass


@dataclass
class Model:
    name: str
    indices: list[int]
    positions: list[tuple[float, float, float]]
    streams: dict[str, bytes]
    submeshes: list[tuple[int, int, int, int]]
    materials: list[dict] = field(default_factory=list)
    node_count: int = 0


def _cstr(b: bytes) -> str:
    return b.split(b"\0", 1)[0].decode("cp932", "replace")


def parse(d: bytes) -> Model:
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    if u(0) != MAGIC or u(0xA0) != MAGIC:
        raise RrmError("bad magic")
    if u(0x94) != len(d):
        raise RrmError("size field mismatch")
    m = u(0x8C)
    r = lambda o: u(m + o)
    name = _cstr(d[m:m + 128])
    mat_off, mat_count = m + r(0x80), r(0x84)
    sub_off, sub_count = m + r(0x90), r(0x94)
    idx_off, idx_count = m + r(0x98), r(0x9C)
    pos_off, vcount = m + r(0xA0), r(0xA4)
    if mat_off != u(0xA8) or idx_off != u(0xB0) or pos_off != u(0xB4):
        raise RrmError("mesh block offsets disagree with file header")
    if idx_off + 4 * idx_count > pos_off:
        raise RrmError("index buffer overlaps positions")
    indices = list(struct.unpack_from(f"<{idx_count}I", d, idx_off))
    if indices and max(indices) >= vcount:
        raise RrmError("index out of range")
    positions = [struct.unpack_from("<3f", d, pos_off + 12 * i) for i in range(vcount)]
    streams = {}
    for i, (sname, stride) in enumerate(STREAMS):
        rel = r(0xA8 + 4 * i)
        if rel and stride:
            off = m + rel
            if off + stride * vcount > len(d):
                raise RrmError(f"stream {sname} overruns file")
            streams[sname] = d[off:off + stride * vcount]
        elif rel:
            raise RrmError(f"unexpected spare stream {i}")
    submeshes = [struct.unpack_from("<4I", d, sub_off + SUBMESH_STRIDE * i) for i in range(sub_count)]
    materials = []
    for i in range(mat_count):
        base = mat_off + i * MATERIAL_STRIDE
        materials.append({"name": _cstr(d[base:base + 128]),
                          "texture": _cstr(d[base + 128:base + 256])})
    if mat_off + mat_count * MATERIAL_STRIDE > len(d):
        raise RrmError("material table overruns file")
    return Model(name, indices, positions, streams, submeshes, materials, u(0x88))


def uv0(model: Model) -> list[tuple[float, float]]:
    s = model.streams.get("uv0", b"")
    return [struct.unpack_from("<2f", s, 8 * i) for i in range(len(s) // 8)]


def normals(model: Model) -> list[tuple[float, float, float]]:
    s = model.streams.get("normal", b"")
    return [struct.unpack_from("<3f", s, 12 * i) for i in range(len(s) // 12)]


def to_obj(model: Model) -> str:
    lines = [f"# {model.name}"]
    lines += [f"v {x:.6g} {y:.6g} {z:.6g}" for x, y, z in model.positions]
    lines += [f"vt {u_:.6g} {1 - v_:.6g}" for u_, v_ in uv0(model)]
    lines += [f"vn {x:.6g} {y:.6g} {z:.6g}" for x, y, z in normals(model)]
    ix = model.indices
    for i in range(0, len(ix) - 2, 3):
        a, b, c = (ix[i] + 1, ix[i + 1] + 1, ix[i + 2] + 1)
        lines.append(f"f {a}/{a}/{a} {b}/{b}/{b} {c}/{c}/{c}")
    return "\n".join(lines) + "\n"
