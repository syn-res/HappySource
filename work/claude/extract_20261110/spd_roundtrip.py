"""Round trip of every distinct spd_ graph through export_route_graphs / apply_route_graphs (unedited -> identical
bytes), plus an edited case (node 0 moved, edge 0 value changed). Writes output/spd_roundtrip.json."""
import sys, json, struct, hashlib, shutil, tempfile
from pathlib import Path
sys.dont_write_bytecode = True
ROOT = Path.cwd(); sys.path[:0] = [str(ROOT), str(ROOT / 'work/claude'), str(ROOT / 'tools'), str(ROOT / 'src/tools')]
import bres, bres_tool, asset_pipeline as ap
seen, rows = set(), []
for p in sorted((ROOT / 'Data/stage').rglob('*.bres')):
    root = bres.parse(bres_tool.load_bres(p))
    for c in root.children[1].children:
        if c.tag != b'FILE' or bres.ps_value(c.prop('name')) != 'path000.spd': continue
        d = c.find(b'FB  ')[0].data[:bres.pi_value(c.prop('size'))]
        h = hashlib.sha256(d).hexdigest()
        if h in seen: continue
        seen.add(h)
        with tempfile.TemporaryDirectory() as t:
            w = Path(t); (w / 'files').mkdir(); (w / 'files' / 'path000.spd').write_bytes(d)
            info = {'route_graphs': ap.export_route_graphs(w)}
            g = json.loads((w / 'graphs' / 'path000.spd.json').read_text())
            g['edges'][0]['value'] ^= 0   # touch nothing yet: force the apply path with an identical re-serialisation
            (w / 'graphs' / 'path000.spd.json').write_text(json.dumps(g), encoding='utf-8')
            ap.apply_route_graphs(w, info)
            same = (w / 'files' / 'path000.spd').read_bytes() == d
            g['nodes'][0]['pos'][0] += 250.0; g['edges'][0]['value'] = 2
            (w / 'graphs' / 'path000.spd.json').write_text(json.dumps(g), encoding='utf-8')
            ap.apply_route_graphs(w, info)
            e = (w / 'files' / 'path000.spd').read_bytes()
            gg = ap.route_graph(e)
            moved = struct.unpack_from('<f', e, gg['nodes'][0])[0]
            val = struct.unpack_from('<I', e, gg['edges'][0] + 12)[0]
            diff = sum(a != b for a, b in zip(d, e))
        rows.append(dict(source=p.relative_to(ROOT).as_posix(), sha256=h, size=len(d), identical=same,
                         edited_node0_x=moved, edited_edge0_value=val, edited_bytes_changed=diff))
        assert same and val == 2 and len(e) == len(d), rows[-1]
out = Path(__file__).parent / 'output' / 'spd_roundtrip.json'
out.write_text(json.dumps(rows, indent=1), 'utf-8')
print(len(rows), 'distinct graphs: unedited identical, edits applied in place ->', out)
