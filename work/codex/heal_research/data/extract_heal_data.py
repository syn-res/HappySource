"""Read-only original BFBR data extraction for cleric heal native anchors."""
from pathlib import Path
import hashlib
import json
import sys

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr, strict_json

OUT = Path(__file__).resolve().parent
sources = [
    "Data/json/action/player_cleric.json",
    "Data/json/action/player_common.json",
    "Data/json/action/player_engineer.json",
    "Data/json/player/PlayerSkillParam.json",
    "Data/json/player/PlayerBasicParam.json",
    "Data/json/player/PlayerEffectParam.json",
    "Data/json/player/PlayerHitParam.json",
    "Data/json/item/BuffSeedParam.json",
    "Data/json/item/ItemBuffParam.json",
    "Data/json/item/ItemCondition.json",
]
report = {"sources": {}, "relevant": {}}
for rel in sources:
    encrypted = (ROOT / rel).read_bytes()
    decoded = decode_bfbr(encrypted, recover_adler=True, return_metadata=True)
    parsed = strict_json(decoded.data, return_metadata=True)
    val = json.loads(parsed.data)
    stem = Path(rel).stem
    (OUT / f"{stem}.exact.json").write_bytes(decoded.data)
    (OUT / f"{stem}.utf8.json").write_bytes(parsed.data)
    report["sources"][rel] = {
        "original_sha256": hashlib.sha256(encrypted).hexdigest(),
        "decoded_sha256": hashlib.sha256(decoded.data).hexdigest(),
        "source_encoding": parsed.source_encoding,
        "recovered_adler": decoded.recovered_adler,
    }
    hits = []
    def walk(node, path):
        if isinstance(node, dict):
            for key, value in node.items():
                if any(s in key.lower() for s in ("heal", "hea_", "cast_pr", "sacred", "sanctuary", "reincarn", "dispel")):
                    hits.append({"path": "/".join(path + [key]), "value": value})
                else:
                    walk(value, path + [key])
        elif isinstance(node, list):
            for index, value in enumerate(node):
                walk(value, path + [str(index)])
    walk(val, [])
    report["relevant"][rel] = hits
(OUT / "heal_data.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
print(json.dumps({rel: len(hits) for rel, hits in report["relevant"].items()}))
