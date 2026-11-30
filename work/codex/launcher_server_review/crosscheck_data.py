"""Compare selected archive claims with our PC 1.70 BFBR data; read-only inputs."""
import hashlib
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT))
import bfbr_decode


def walk(value, path=""):
    if isinstance(value, dict):
        for key, child in value.items():
            yield path + "/" + str(key), child
            yield from walk(child, path + "/" + str(key))
    elif isinstance(value, list):
        for n, child in enumerate(value):
            yield from walk(child, path + "/" + str(n))


def main():
    rows = []
    catalogs = {}
    paths = ["game/KeyboardCustomize.json", "rank/MedalRankParam.json", "bot/BotSetting.json"]
    paths += ["item/" + name for name in ("ItemSeedParam.json", "ItemSeedParamDLC.json", "ItemSeedParamBOT.json")]
    for name in paths:
        path = ROOT / "Data/json" / name
        source = path.read_bytes()
        decoded = bfbr_decode.decode_bfbr(source, recover_adler=True, return_metadata=True)
        view = bfbr_decode.strict_json(decoded.data, return_metadata=True)
        obj = json.loads(view.data)
        row = dict(path=path.relative_to(ROOT).as_posix(), source_sha256=hashlib.sha256(source).hexdigest(),
                   payload_sha256=hashlib.sha256(decoded.data).hexdigest(), encoding=view.source_encoding,
                   adler_recovered=decoded.recovered_adler, top_level_keys=list(obj))
        if name.startswith("game/"):
            row["data"] = obj
        elif name.startswith("item/"):
            items = [(p, v) for p, v in walk(obj) if isinstance(v, dict) and "ItemType" in v and "Rare" in v]
            catalogs[name] = {p.rsplit("/", 1)[-1] for p, v in items}
            mismatches = [(p, v) for p, v in items if "Weight" in v and v["Rare"] != v["Weight"]]
            row.update(items=len(items), rarity_weight_mismatches=len(mismatches),
                       items_with_explicit_weight=sum("Weight" in v for p, v in items),
                       first_item_keys=list(items[0][1]) if items else [],
                       mismatch_examples=[dict(key=p, Rare=v["Rare"], Weight=v["Weight"], ItemType=v["ItemType"])
                                          for p, v in mismatches[:5]])
        else:
            row["selected_literals"] = {p: v for p, v in walk(obj)
                if not isinstance(v, (dict, list)) and any(term in p for term in (
                    "EquipmentTotalRare", "TARGET_TRANSFORM_RANGE", "JOIN_TEAM_SKILL_CANCEL_TIME", "JOIN_TEAM_SKILL_REJECT_TIME"))}
        rows.append(row)
        print(name, {k: v for k, v in row.items() if k in ("top_level_keys", "items", "rarity_weight_mismatches", "adler_recovered")})
    overlaps = {a + " vs " + b: len(catalogs[a] & catalogs[b])
                for n, a in enumerate(catalogs) for b in list(catalogs)[n+1:]}
    report = dict(scope="Selected original PC 1.70 literals; archive/community interpretations remain separate",
                  files=rows, catalog_key_overlaps=overlaps)
    (HERE / "data_crosscheck.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", "utf-8")


if __name__ == "__main__":
    main()
