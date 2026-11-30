"""Cross-reference map of Happy Wars assets (read-only).

Indexes every BRES entry in Data/, then resolves references:
  - model materials -> textures (same container / shared gimmick pack / elsewhere / missing)
  - action/gimmick JSON animeName_ -> clip files (.rra/.rrt/.rrl)
  - effect labels (label_) -> ef_<label>.gfx; effect params (paramName_) -> PlayerEffectParam entries
  - sound ids (seId_, BgmID) -> XACT cues in Se.xsb / BGM.xsb (SE%06d, BGM%05d)
  - GimmickModelParam -> model, collision and action files
Writes work/claude/asset_map.json and prints a summary.
"""
import collections
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres  # noqa: E402
import rrm  # noqa: E402
from bfbr_decode import decode_bfbr, strip_json_comments  # noqa: E402


def load_json(path):
    raw = decode_bfbr(path.read_bytes(), recover_adler=True)
    for enc in ("utf-8-sig", "cp932"):
        try:
            return json.loads(strip_json_comments(raw.decode(enc)))
        except (UnicodeDecodeError, json.JSONDecodeError):
            continue
    return None


def walk(o, key):
    """Yield every value stored under key anywhere in a JSON tree."""
    if isinstance(o, dict):
        for k, v in o.items():
            if k == key:
                yield v
            yield from walk(v, key)
    elif isinstance(o, list):
        for v in o:
            yield from walk(v, key)


def xsb_cues(path):
    b = path.read_bytes()
    return {m.group().decode() for m in re.finditer(rb"(?:SE|BGM|V)[0-9]{5,6}", b)}


def main():
    index = collections.defaultdict(list)       # lower entry name -> [container]
    containers = {}                             # container -> Counter of extensions
    models = []                                 # (container, entry name, data)
    for p in sorted((ROOT / "Data").rglob("*.bres")):
        rel = p.relative_to(ROOT).as_posix()
        root = bres.parse(decode_bfbr(p.read_bytes(), recover_adler=True))
        counts = collections.Counter()
        for n, c, s, f, fb in bres.files(root):
            counts[n.rsplit(".", 1)[-1].lower()] += 1
            index[n.lower()].append(rel)
            if n.lower().endswith(".rrm"):
                models.append((rel, n, fb[:s]))
        containers[rel] = dict(counts)

    # Textures referenced by model materials.
    tex = collections.Counter()
    missing_tex = collections.Counter()
    borrowed = collections.Counter()
    for rel, name, data in models:
        try:
            m = rrm.parse(data)
        except Exception:
            continue
        for mat in m.materials:
            if not mat["texture"]:
                continue
            dds = mat["texture"].rsplit(".", 1)[0].lower() + ".dds"
            where = index.get(dds, [])
            if rel in where:
                tex["same container"] += 1
            elif any(w.startswith("Data/gimmick/") and "gimmick/" in rel for w in where):
                tex["shared gimmick pack"] += 1
                borrowed[(dds, sorted(where)[0])] += 1
            elif where:
                tex["other container"] += 1
                borrowed[(dds, sorted(where)[0])] += 1
            elif any(k.startswith(dds[:-5]) and k.endswith(".dds") and k[len(dds) - 5:-4].isdigit()
                     for k in index if rel in index[k]):
                # Character items: the material names variant 0; ItemSeedParam DataIDs pick a colour
                # variant texture (cacc1002300.psd -> cacc1002303.dds in the same container).
                tex["item colour variant"] += 1
            else:
                tex["missing"] += 1
                missing_tex[(rel.split("/")[1], mat["texture"])] += 1

    # Action / gimmick JSON references.
    clip_names = {n.rsplit(".", 1)[0] for n in index if n.endswith((".rra", ".rrt", ".rrl"))}
    effect_names = {n[3:-4] for n in index if n.startswith("ef_") and n.endswith(".gfx")}
    se_cues = xsb_cues(ROOT / "Data/audio/Se.xsb")
    bgm_cues = xsb_cues(ROOT / "Data/audio/BGM.xsb")
    effect_params = load_json(ROOT / "Data/json/player/PlayerEffectParam.json") or {}
    param_keys = set()
    for v in walk(effect_params, "paramName_"):
        pass
    def collect_keys(o):
        if isinstance(o, dict):
            for k, v in o.items():
                param_keys.add(k)
                collect_keys(v)
    collect_keys(effect_params)

    refs = {"anim": collections.Counter(), "effect": collections.Counter(), "param": collections.Counter(),
            "se": collections.Counter()}
    unresolved = {k: collections.Counter() for k in refs}
    per_file = {}
    for p in sorted((ROOT / "Data/json").rglob("*.json")):
        j = load_json(p)
        if j is None:
            continue
        rel = p.relative_to(ROOT).as_posix()
        stats = collections.Counter()
        for a in walk(j, "animeName_"):
            ok = isinstance(a, str) and a.lower() in clip_names
            refs["anim"][ok] += 1
            stats["anim_ok" if ok else "anim_missing"] += 1
            if not ok:
                unresolved["anim"][str(a)] += 1
        for lab in walk(j, "label_"):
            if not isinstance(lab, str):
                continue
            ok = lab.lower() in effect_names
            refs["effect"][ok] += 1
            stats["effect_ok" if ok else "effect_missing"] += 1
            if not ok:
                unresolved["effect"][lab] += 1
        for prm in walk(j, "paramName_"):
            if not isinstance(prm, str):
                continue
            ok = prm in param_keys
            refs["param"][ok] += 1
            if not ok:
                unresolved["param"][prm] += 1
        for se in list(walk(j, "seId_")) + list(walk(j, "BgmID")):
            if not isinstance(se, (int, float)):
                continue
            ok = f"SE{int(se):06d}" in se_cues or f"BGM{int(se):05d}" in bgm_cues
            refs["se"][ok] += 1
            stats["se_ok" if ok else "se_missing"] += 1
            if not ok:
                unresolved["se"][int(se)] += 1
        if stats:
            per_file[rel] = dict(stats)

    # Gimmick types -> files.
    gp = load_json(ROOT / "Data/json/gimmick/GimmickModelParam.json")["JsonGimmickParam"]["modelParams_"]
    gimmicks = {}
    for t, p in gp.items():
        entry = {"models": {}, "collisions": {}, "acts": None}
        for i in range(4):
            mn = p.get(f"modelName{i}_")
            if mn:
                entry["models"][mn] = index.get(mn.lower() + ".rrm", [])[:2]
            cn = p.get(f"collisionName{i}_")
            if cn:
                entry["collisions"][cn] = index.get(cn.lower(), [])[:2]
        acts = p.get("actsName_")
        if acts:
            entry["acts"] = acts if (ROOT / "Data/json/gimmick" / f"{acts}.json").exists() else f"{acts} (missing)"
        gimmicks[t] = entry

    out = {
        "containers": len(containers),
        "entries": sum(len(v) for v in index.values()),
        "by_extension": dict(sum((collections.Counter(c) for c in containers.values()), collections.Counter())),
        "texture_resolution": dict(tex),
        "textures_missing": {f"{k[0]}:{k[1]}": v for k, v in missing_tex.most_common()},
        "textures_borrowed_top": {f"{k[0]} <- {k[1]}": v for k, v in borrowed.most_common(40)},
        "references": {k: {"resolved": v[True], "unresolved": v[False]} for k, v in refs.items()},
        "unresolved_top": {k: dict(v.most_common(25)) for k, v in unresolved.items()},
        "sound_cues": {"Se.xsb": len(se_cues), "BGM.xsb": len(bgm_cues)},
        "gimmick_types": gimmicks,
        "json_files": per_file,
        "container_contents": containers,
    }
    (HERE / "asset_map.json").write_text(json.dumps(out, indent=1, ensure_ascii=False), encoding="utf-8")
    summary = {k: out[k] for k in ("containers", "entries", "by_extension", "texture_resolution", "references",
                                   "sound_cues")}
    print(json.dumps(summary, indent=1))
    print("missing textures (top):", list(out["textures_missing"].items())[:15])
    print("unresolved:", {k: list(v.items())[:10] for k, v in out["unresolved_top"].items()})


main()
