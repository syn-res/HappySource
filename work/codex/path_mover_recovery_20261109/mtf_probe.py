"""Decode MFT0 geometry groups and compare them with companion CCP triangles."""
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / 'work/claude'))
import ccp


def chunks(data, start=0, end=None):
    end = len(data) if end is None else end
    rows = []
    while start < end:
        tag, size, kind = struct.unpack_from('<4sI4s', data, start)
        assert tag in (b'RIFF', b'LIST') and size >= 12 and start + size <= end
        children = chunks(data, start + 12, start + size) if data[start + 12:start + 16] in (b'RIFF', b'LIST') else []
        rows.append(dict(offset=start, size=size, kind=kind.decode(), children=children))
        start += size
    assert start == end
    return rows


def descendants(rows):
    for row in rows:
        yield row
        yield from descendants(row['children'])


def decode(data):
    root = chunks(data)
    all_rows = list(descendants(root))
    pool_chunk = next(row for row in all_rows if row['kind'] == 'SPT0')
    pool_array = next(row for row in descendants(pool_chunk['children']) if row['kind'] == 'ARR0')
    pool_start = pool_array['offset'] + struct.unpack_from('<I', data, pool_array['offset'] + 32)[0]
    pool = data[pool_start:pool_array['offset'] + pool_array['size']]

    def text(offset):
        return pool[offset:].split(b'\0', 1)[0].decode('cp932')

    arrays = {}
    for row in all_rows:
        if row['kind'] != 'ARR0':
            continue
        off = row['offset']
        type_name, type_length, semantic, semantic_length, count, first = struct.unpack_from('<6I', data, off + 12)
        kind = text(type_name)
        code = {'FLOAT': 'f', 'USHORT': 'H', 'CHAR': 'B'}[kind]
        assert len(kind) == type_length
        assert count * struct.calcsize(code) + first == row['size']
        arrays[off] = dict(type=kind, semantic=text(semantic), count=count,
                           values=struct.unpack_from(f'<{count}{code}', data, off + first))
    coord_row = next(row for row in all_rows if row['kind'] == 'SCT0')
    coords = next(arrays[row['offset']]['values'] for row in coord_row['children'] if row['kind'] == 'ARR0')
    assert len(coords) % 3 == 0
    vertices = list(zip(coords[::3], coords[1::3], coords[2::3]))
    groups = []
    for row in all_rows:
        if row['kind'] != 'PLT0':
            continue
        header = next(child for child in row['children'] if child['kind'] == 'PLH0')
        fields = struct.unpack_from('<6I', data, header['offset'] + 12)
        topology, topology_length, attribute, attribute_length, _, _ = fields
        assert text(topology) == 'VERTEX' and topology_length == 6
        label = text(attribute)
        assert len(label) == attribute_length
        indices = next(arrays[child['offset']]['values'] for child in row['children'] if child['kind'] == 'ARR0')
        assert len(indices) % 3 == 0 and max(indices) < len(vertices)
        groups.append(dict(attribute=label, indices=indices))
    return vertices, groups


def triangle_key(triangle):
    return tuple(sorted(tuple(round(value, 3) for value in vertex) for vertex in triangle))


def main():
    rows = []
    for path in sorted((ROOT / 'work/claude/goal/sligB_x').glob('*.mtf')):
        data = path.read_bytes()
        vertices, groups = decode(data)
        attributed = {}
        for group in groups:
            idx = group['indices']
            for i in range(0, len(idx), 3):
                key = triangle_key([vertices[index] for index in idx[i:i + 3]])
                attributed.setdefault(key, set()).add(group['attribute'])
        parts = ccp.parse(path.with_suffix('.ccp').read_bytes())
        collision = Counter(triangle_key([verts[index] for index in indices[i:i + 3]])
                            for verts, indices in parts for i in range(0, len(indices), 3))
        matches = set(collision) & attributed.keys()
        result = dict(file=path.name, sha256=sha256(data).hexdigest(), vertices=len(vertices),
                      groups=[dict(attribute=g['attribute'], triangles=len(g['indices']) // 3) for g in groups],
                      unique_mtf_triangles=len(attributed), ccp_triangles=sum(collision.values()),
                      unique_ccp_triangles=len(collision), matched_unique_triangles=len(matches),
                      matched_ccp_copies=sum(collision[key] for key in matches),
                      ambiguous_attributes=sum(len(attributed[key]) > 1 for key in matches))
        rows.append(result)
        print(json.dumps(result), flush=True)
    (HERE / 'output/mtf_geometry.json').write_text(json.dumps(rows, indent=2) + '\n', 'utf-8')


if __name__ == '__main__':
    main()
