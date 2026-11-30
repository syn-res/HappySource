def edit(p, pairs):
    s = open(p, encoding='utf-8').read()
    for o, n in pairs:
        assert s.count(o) == 1, (p, o[:70]); s = s.replace(o, n)
    open(p, 'w', encoding='utf-8').write(s)

edit('src/tools/asset_pipeline.py', [
    ('''def export_uv_anims(work: Path) -> list[dict]:''',
     '''def route_graph(d: bytes) -> dict:
    """Bot route graph 'spd_' (path000.spd; work/claude/extract_20261110/FINDINGS.md section 14a): version 1, node /
    edge / group counts at +0x08 / +0x0C / +0x10, then their u32 absolute-offset arrays from +0x14. Node: float3
    position, float at +0x0C (INFERRED clearance radius), incident count +0x34, list offset +0x38, edge ids from +0x3C.
    Edge (48 bytes): node ids +0x00 / +0x04, kind +0x08 (1 = skipped by the native nearest-edge scan 439E00; INFERRED
    drop), value +0x0C (native accepts 0 only; INFERRED passage condition), override +0x14 (-1 = use +0x0C)."""
    if d[:4] != b"spd_" or struct.unpack_from("<I", d, 4)[0] != 1:
        raise SystemExit("not a version-1 spd_ route graph")
    nn, ne, ng = struct.unpack_from("<3I", d, 8)
    no = struct.unpack_from(f"<{nn}I", d, 0x14)
    eo = struct.unpack_from(f"<{ne}I", d, 0x14 + 4 * nn)
    return {"nodes": list(no), "edges": list(eo), "groups": ng}


def export_route_graphs(work: Path) -> list[dict]:
    """Each spd_ graph as graphs/<name>.json: node positions and radius, edge kind / value / override. Values can be
    edited; counts, node ids, incidence lists and groups stay (patched in place). The rebuild's bots do not read this
    graph yet (they route on the navm mesh), so edits are verified by the import round trip only."""
    out = []
    for f in sorted((work / "files").glob("*.spd")):
        d = f.read_bytes()
        if d[:4] != b"spd_":
            continue
        g = route_graph(d)
        nodes = [{"pos": list(struct.unpack_from("<3f", d, o)), "radius": struct.unpack_from("<f", d, o + 12)[0]}
                 for o in g["nodes"]]
        edges = [dict(zip(("a", "b", "kind", "value"), struct.unpack_from("<4I", d, o)),
                      override=struct.unpack_from("<i", d, o + 0x14)[0]) for o in g["edges"]]
        text = json.dumps({"nodes": nodes, "edges": edges}, indent=0) + "\n"
        target = work / "graphs" / (f.name + ".json")
        target.parent.mkdir(exist_ok=True)
        target.write_text(text, encoding="utf-8")
        out.append({"name": f.name, "json_sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()})
    return out


def apply_route_graphs(work: Path, info: dict) -> None:
    for m in info.get("route_graphs", []):
        text = (work / "graphs" / (m["name"] + ".json")).read_text(encoding="utf-8")
        if hashlib.sha256(text.encode("utf-8")).hexdigest() == m["json_sha256"]:
            continue
        f = work / "files" / m["name"]
        d = bytearray(f.read_bytes())
        g = route_graph(bytes(d))
        edited = json.loads(text)
        if len(edited["nodes"]) != len(g["nodes"]) or len(edited["edges"]) != len(g["edges"]):
            raise SystemExit(f"{m['name']}: node / edge counts must stay {len(g['nodes'])} / {len(g['edges'])}")
        for n, o in zip(edited["nodes"], g["nodes"]):
            struct.pack_into("<4f", d, o, *map(float, n["pos"]), float(n["radius"]))
        for e, o in zip(edited["edges"], g["edges"]):
            if struct.unpack_from("<2I", d, o) != (e["a"], e["b"]):
                raise SystemExit(f"{m['name']}: edge node ids cannot change (incidence lists are not rebuilt)")
            struct.pack_into("<2I", d, o + 8, int(e["kind"]), int(e["value"]))
            struct.pack_into("<i", d, o + 0x14, int(e["override"]))
        f.write_bytes(bytes(d))


def export_uv_anims(work: Path) -> list[dict]:'''),
    ('''        apply_surfaces(work, info)
        compress_movies(work, info)''', '''        apply_surfaces(work, info)
        apply_route_graphs(work, info)
        compress_movies(work, info)'''),
    ('''        surfaces = export_surfaces(work)
    else:''', '''        surfaces = export_surfaces(work)
        route_graphs = export_route_graphs(work)
    else:'''),
    ('''            "surfaces": surfaces}''', '''            "surfaces": surfaces, "route_graphs": route_graphs}'''),
])
edit('src/tools/asset_pipeline.py', [('''    movies, models, collisions, clips, effects, navmeshes, paths, uv_anims, surfaces = [], [], [], [], [], [], [], [], []''',
'''    movies, models, collisions, clips, effects, navmeshes, paths, uv_anims, surfaces = [], [], [], [], [], [], [], [], []
    route_graphs = []''')])
print('ok')
