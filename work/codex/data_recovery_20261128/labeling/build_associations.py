"""Build contextual labeling hints from recovered parameter references."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
PACKAGE = HERE.parent
PROJECT = PACKAGE.parents[2]
sys.path.insert(0, str(PROJECT))
from bfbr_decode import strip_json_comments


def file_sha(path):
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


def source_json(relative, recovery):
    path = PACKAGE / relative
    raw = path.read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    if digest != recovery[relative]:
        raise ValueError(f"Recovered source differs from manifest: {relative}")
    try:
        text = raw.decode("utf-8-sig")
    except UnicodeDecodeError:
        text = raw.decode("cp932")

    def unique_object(pairs):
        result = dict(pairs)
        if len(result) != len(pairs):
            raise ValueError(f"Repeated member in association source: {relative}")
        return result

    return json.loads(strip_json_comments(text), object_pairs_hook=unique_object), digest


def main():
    manifest = json.loads((PACKAGE / "manifest.json").read_bytes())
    recovery = {"Data/" + entry["path"]: entry["output_sha256"] for entry in manifest["entries"]}
    member_index = defaultdict(list)
    archive_index = defaultdict(list)
    for archive in json.loads((PACKAGE / "archive_manifest.json").read_bytes())["archives"]:
        archive_path = archive["archive"]
        archive_index[Path(archive_path).stem.casefold()].append(archive_path)
        for entry in json.loads((PACKAGE / archive["manifest"]).read_bytes())["aset"]:
            if "file" in entry:
                member_index[entry["name"].casefold()].append({
                    "container": archive_path,
                    "member": entry["name"],
                    "member_sha256": entry["sha256"],
                })

    model_source = "Data/json/gimmick/GimmickModelParam.json"
    model_json, model_hash = source_json(model_source, recovery)
    models = model_json["JsonGimmickParam"]["modelParams_"]
    stage_source = "Data/json/stage/gemini_stage_table.json"
    stage_json, stage_hash = source_json(stage_source, recovery)
    stages = stage_json["JsonStageInfomationTable"]["stage_"]
    containers = {}
    loose_sources = {}

    def container(path):
        return containers.setdefault(path, {"gimmick_types": [], "stage_ids": [], "evidence": []})

    gimmick_records = {}
    counters = Counter()
    unresolved = []
    for gimmick_type, fields in models.items():
        record = {"source": model_source, "source_sha256": model_hash,
                  "model_references": [], "collision_references": [], "action_reference": None}
        for field, value in fields.items():
            if not re.fullmatch(r"(?:modelName|collisionName)\d+_", field):
                continue
            kind = "model" if field.startswith("modelName") else "collision"
            lookup = value + ".rrm" if kind == "model" else value
            matches = member_index.get(lookup.casefold(), []) if value else []
            pointer = f"/JsonGimmickParam/modelParams_/{gimmick_type}/{field}"
            entry = {"field": field, "value": value, "source_pointer": pointer,
                     "resolution": "case_insensitive_member_name", "matches": matches}
            record[kind + "_references"].append(entry)
            counters[kind + "_references"] += 1
            if value and not matches:
                unresolved.append({"source": model_source, "source_pointer": pointer, "value": value})
            for match in matches:
                item = container(match["container"])
                if gimmick_type not in item["gimmick_types"]:
                    item["gimmick_types"].append(gimmick_type)
                item["evidence"].append({"source": model_source, "source_sha256": model_hash,
                                         "source_pointer": pointer, "value": value,
                                         "member": match["member"], "member_sha256": match["member_sha256"]})
                counters[kind + "_member_matches"] += 1
        acts = fields.get("actsName_")
        if acts:
            path = "Data/json/gimmick/" + acts + ".json"
            pointer = f"/JsonGimmickParam/modelParams_/{gimmick_type}/actsName_"
            found = path in recovery
            record["action_reference"] = {"field": "actsName_", "value": acts,
                                          "source_pointer": pointer, "path": path,
                                          "exists": found, "sha256": recovery.get(path)}
            counters["action_references"] += 1
            if found:
                info = loose_sources.setdefault(path, {"gimmick_types": [], "source_sha256": recovery[path], "evidence": []})
                info["gimmick_types"].append(gimmick_type)
                info["evidence"].append({"source": model_source, "source_sha256": model_hash,
                                         "source_pointer": pointer, "value": acts})
            else:
                unresolved.append({"source": model_source, "source_pointer": pointer, "value": acts})
        gimmick_records[gimmick_type] = record

    stage_records = {}
    stage_fields = ("id_", "NameTextID", "HelpTextID", "BgmId", "StageSize", "MenuNum")
    for stage_id, fields in stages.items():
        pointers = {field: f"/JsonStageInfomationTable/stage_/{stage_id}/{field}"
                    for field in stage_fields if field in fields}
        values = {field: fields[field] for field in pointers}
        matches = [path for path in archive_index.get(stage_id.casefold(), [])
                   if path.startswith("Data/stage/")]
        stage_records[stage_id] = {"source": stage_source, "source_sha256": stage_hash,
                                   "fields": values, "field_pointers": pointers,
                                   "containers": matches}
        for path in matches:
            info = container(path)
            info["stage_ids"].append(stage_id)
            info["stage_name_keys"] = [values["NameTextID"]] if "NameTextID" in values else []
            info["evidence"].append({"source": stage_source, "source_sha256": stage_hash,
                                     "source_pointer": f"/JsonStageInfomationTable/stage_/{stage_id}",
                                     "fields": values})

    previous_path = PROJECT / "work/claude/asset_map.json"
    old = json.loads(previous_path.read_bytes())["gimmick_types"]
    previous_models = {(kind, name, container) for kind, entry in old.items()
                       for name, paths in entry["models"].items() for container in paths}
    actual_models = {(kind, ref["value"], match["container"]) for kind, entry in gimmick_records.items()
                     for ref in entry["model_references"] for match in ref["matches"]}
    summary = {
        "gimmick_types": len(gimmick_records),
        "gimmick_containers": sum(bool(v["gimmick_types"]) for v in containers.values()),
        "action_source_files": len(loose_sources),
        "stage_table_rows": len(stage_records),
        "stage_table_rows_with_archives": sum(bool(v["containers"]) for v in stage_records.values()),
        "stage_containers": sum(bool(v["stage_ids"]) for v in containers.values()),
        "unresolved_references": len(unresolved),
        **dict(counters),
    }
    result = {
        "schema_version": 1,
        "matching": "Literal JSON values matched to case-insensitive BRES member names or exact loose paths. Stage table keys matched to stage archive stems.",
        "sources": {model_source: model_hash, stage_source: stage_hash},
        "summary": summary,
        "containers": dict(sorted(containers.items())),
        "loose_sources": dict(sorted(loose_sources.items())),
        "gimmicks": gimmick_records,
        "stages": stage_records,
        "unresolved": unresolved,
        "previous_asset_map_comparison": {
            "source": "work/claude/asset_map.json", "sha256": file_sha(previous_path),
            "previous_model_container_links": len(previous_models),
            "current_model_container_links": len(actual_models),
            "additional_links": [list(t) for t in sorted(actual_models - previous_models)],
            "previous_links_missing_now": [list(t) for t in sorted(previous_models - actual_models)],
        },
    }
    (HERE / "known_associations.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
