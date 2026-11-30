"""Inventory shipped stage mover inputs and format records without modifying Data."""
from collections import Counter, defaultdict
from hashlib import sha256
import json
from math import dist
from pathlib import Path
import re
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / 'work/claude')]
import bres_tool
from bfbr_decode import decode_bfbr, strict_json
import mtf_probe


def objects(value):
    if isinstance(value, dict):
        yield value
        for child in value.values():
            yield from objects(child)
    elif isinstance(value, list):
        for child in value:
            yield from objects(child)


def path_rows(data):
    rows = []
    count, = struct.unpack_from('<I', data)
    for index in range(count):
        offset = 4 + 52 * index
        name, opaque, points, loop, start, step, last = struct.unpack_from('<20s12sIIIff', data, offset)
        coords = [struct.unpack_from('<3f', data, start + i * 12) for i in range(points)]
        lengths = [dist(a, b) for a, b in zip(coords, coords[1:])]
        rows.append(dict(name=name.split(b'\0', 1)[0].decode('ascii'), opaque=opaque.hex(),
                         count=points, loop=loop, step=step, last=last, start=coords[0], end=coords[-1],
                         chord_sum=round(sum(lengths), 4), last_chord=round(lengths[-1], 4),
                         min_chord=round(min(lengths), 4), max_chord=round(max(lengths), 4),
                         close_chord=round(dist(coords[-1], coords[0]), 4)))
    return rows


def graph_summary(data):
    magic, version, nodes, edges, groups = struct.unpack_from('<4s4I', data)
    assert magic == b'spd_' and version == 1
    offset_count = nodes + edges + groups
    offsets = struct.unpack_from(f'<{offset_count}I', data, 20)
    assert offsets[0] == 20 + 4 * offset_count
    assert offsets[-1] < len(data) and all(a < b for a, b in zip(offsets, offsets[1:]))
    endpoints = [struct.unpack_from('<2I', data, off) for off in offsets[nodes:nodes + edges]]
    assert all(a < nodes and b < nodes for a, b in endpoints)
    incidents = 0
    edge_incidents = Counter()
    for node, off in enumerate(offsets[:nodes]):
        count, array = struct.unpack_from('<2I', data, off + 0x34)
        assert array == off + 0x3c and array + count * 4 == offsets[node + 1]
        references = struct.unpack_from(f'<{count}I', data, array)
        assert all(node in endpoints[edge] for edge in references)
        incidents += count
        edge_incidents.update(references)
    for index, off in enumerate(offsets[nodes + edges:]):
        group, *counts = struct.unpack_from('<4I', data, off)
        arrays = struct.unpack_from('<3I', data, off + 0x30)
        assert group == index and arrays[0] == off + 0x3c
        assert all(a + n * 4 == b for a, n, b in zip(arrays, counts, arrays[1:]))
        end = offsets[nodes + edges + index + 1] if index + 1 < groups else len(data)
        assert arrays[2] + counts[2] * 4 == end
    return dict(nodes=nodes, edges=edges, groups=groups, incidents=incidents,
                edge_reference_counts=dict(Counter(edge_incidents.values())))


def uv_clip_summary(data):
    magic, header, _, size = struct.unpack_from('<4I', data)
    table, tracks, keys, tracks_again, frames, _ = struct.unpack_from('<6I', data, 0xa0)
    assert (magic, header, size) == (0x013290dd, 0x20, len(data))
    assert tracks == tracks_again and keys == table + 160 * tracks
    assert header + keys <= len(data) and frames > 0
    used = 0
    rows = []
    for i in range(tracks):
        off = header + table + i * 160
        name = data[off:off + 128].split(b'\0', 1)[0].decode('cp932')
        channels = list(struct.iter_unpack('<2I', data[off + 128:off + 152]))
        for first, count in channels:
            start = header + keys + 20 * first
            assert start + 20 * count <= len(data)
            keyframes = [struct.unpack_from('<I', data, start + k * 20)[0] for k in range(count)]
            assert all(0 <= frame < frames for frame in keyframes)
            assert all(a <= b for a, b in zip(keyframes, keyframes[1:]))
            used = max(used, first + count)
        rows.append(dict(name=name, channels=channels))
    return dict(frames=frames, key_count=used, tail_bytes=len(data) - (header + keys + used * 20), tracks=rows)


def main():
    out = HERE / 'output'
    out.mkdir(exist_ok=True)
    assets = defaultdict(dict)
    for path in sorted((ROOT / 'Data/stage').rglob('*.bres')):
        payload = bres_tool.load_bres(path)
        for entry in bres_tool.bres.parse(payload).find(b'ASET')[0].find(b'FILE'):
            name = bres_tool.bres.ps_value(entry.prop('name'))
            ext = Path(name).suffix.lower()
            if ext not in {'.gpt', '.mtf', '.emt', '.rrt'} and name != 'path000.spd':
                continue
            size = bres_tool.bres.pi_value(entry.prop('size'))
            data = entry.find(b'FB  ')[0].data[:size]
            digest = sha256(data).hexdigest()
            info = assets[ext].get(digest)
            if info is None:
                info = dict(size=size, containers=[], header=data[:96].hex())
                if ext == '.gpt':
                    info['paths'] = path_rows(data)
                if ext == '.spd':
                    info['graph'] = graph_summary(data)
                if ext == '.rrt':
                    info['uv_clip'] = uv_clip_summary(data)
                if ext == '.mtf':
                    info['tags'] = [tag.decode() for tag in re.findall(rb'(?:RIFF|MFT0|MFH0|SCL0|SCT0|SCH0|ARR0)', data)]
                    vertices, groups = mtf_probe.decode(data)
                    info['geometry'] = dict(vertices=len(vertices),
                        groups=[dict(attribute=g['attribute'], triangles=len(g['indices']) // 3) for g in groups])
                if ext == '.emt':
                    info['strings'] = [s.decode() for s in re.findall(rb'[a-zA-Z][a-zA-Z0-9_.-]{3,}\x00', data)[:50]]
                assets[ext][digest] = info
            info['containers'].append(f'{path.relative_to(ROOT).as_posix()}:{name}')
    placements = {}
    for path in sorted((ROOT / 'Data/json/stage').glob('*_stage_gimmick.json')):
        data = json.loads(strict_json(decode_bfbr(path.read_bytes(), recover_adler=True)))
        rows = [row for row in objects(data) if any(
            isinstance(value, str) and value in {'Raft', 'Fish', 'CircuitDamage', 'RaftHarbor'}
            for value in row.values())]
        if rows:
            placements[path.stem.removesuffix('_stage_gimmick')] = rows
    (out / 'corpus.json').write_text(json.dumps(dict(assets=assets, placements=placements), indent=2) + '\n', 'utf-8')
    for ext, entries in sorted(assets.items()):
        print(ext, 'distinct', len(entries), 'members', sum(len(row['containers']) for row in entries.values()))
    paths = [p for item in assets['.gpt'].values() for p in item['paths']]
    print('GPT records', len(paths), 'opaque', Counter(p['opaque'] for p in paths).most_common(8))
    names_and_payloads = {(member.split(':', 1)[1], digest)
                          for digest, row in assets['.gpt'].items() for member in row['containers']}
    print('GPT name/payload pairs', len(names_and_payloads))
    graphs = [row['graph'] for row in assets['.spd'].values()]
    print('SPD unique graph totals', {k: sum(row[k] for row in graphs) for k in ('nodes', 'edges', 'groups')})
    clips = [row['uv_clip'] for row in assets['.rrt'].values()]
    tracks = [track for clip in clips for track in clip['tracks']]
    print('RRT unique clip totals', len(tracks), 'tracks', sum(clip['key_count'] for clip in clips), 'keys',
          Counter(tuple(count > 0 for _, count in track['channels']) for track in tracks))
    surfaces = [row['geometry'] for row in assets['.mtf'].values()]
    print('MTF unique geometry totals', sum(row['vertices'] for row in surfaces), 'vertices',
          sum(group['triangles'] for row in surfaces for group in row['groups']), 'triangles')
    for name, rows in placements.items():
        print(name, 'mover placements', len(rows))


if __name__ == '__main__':
    main()
