"""Tabulate spawn structures (CastleMonument, FieldMonument) for every stage gimmick table."""
import collections
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT)]
from bfbr_decode import decode_bfbr, strip_json_comments  # noqa: E402

out = {}
for f in sorted((ROOT / "Data/json/stage").glob("*_stage_gimmick.json")):
    raw = decode_bfbr(f.read_bytes(), recover_adler=True)
    try:
        text = raw.decode("utf-8-sig")
    except UnicodeDecodeError:
        text = raw.decode("cp932")
    g = json.loads(strip_json_comments(text))["JsonStageSetTable"]["gimmickArrangeParam_"]
    castles = {k: (round(v["transX_"]), round(v["transY_"]), round(v["transZ_"]))
               for k, v in g.items() if v.get("gimmickType_") == "CastleMonument"}
    towers = sorted((v.get("param0_"), k, round(v["transX_"]), round(v["transZ_"]))
                    for k, v in g.items() if v.get("gimmickType_") == "FieldMonument")
    stage = f.name.replace("_stage_gimmick.json", "")
    out[stage] = {"castles": castles, "towers": towers,
                  "types": collections.Counter(v.get("gimmickType_") for v in g.values())}
    print(f"{stage:16s} castles {len(castles)}  towers {len(towers)}  numbers {[t[0] for t in towers]}  "
          f"castle x {[c[0] for c in castles.values()]}  tower x {[t[2] for t in towers]}")
(HERE / "spawn_table.json").write_text(json.dumps(out, indent=1, default=str))
