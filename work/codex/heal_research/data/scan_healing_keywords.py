"""Read all original JSON files and record healing-related key/value references."""
from pathlib import Path
import hashlib
import json
import sys

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr, strict_json

out = {"files": [], "matches": [], "errors": []}
def walk(value, path, source):
    if isinstance(value, dict):
        for key, val in value.items():
            child = path + [key]
            if "heal" in key.lower() or "heal" in str(val).lower() and not isinstance(val, (dict, list)):
                out["matches"].append({"source":source,"path":"/".join(child),"value":val})
            if not ("heal" in key.lower() and isinstance(val, (dict,list))):
                walk(val, child, source)
    elif isinstance(value,list):
        for n,val in enumerate(value):
            walk(val,path+[str(n)],source)
for path in sorted((ROOT/"Data/json").rglob("*.json")):
    source = path.relative_to(ROOT).as_posix()
    data=path.read_bytes()
    try:
        decoded=decode_bfbr(data,recover_adler=True,return_metadata=True)
        view=strict_json(decoded.data,return_metadata=True)
        value=json.loads(view.data)
        out["files"].append({"source":source,"sha256":hashlib.sha256(data).hexdigest(),
                              "recovered_adler":decoded.recovered_adler,"source_encoding":view.source_encoding})
        walk(value,[],source)
    except Exception as exc:
        out["errors"].append({"source":source,"error":str(exc)})
Path(__file__).with_name("all_json_heal_keywords.json").write_text(json.dumps(out,indent=2,ensure_ascii=False)+"\n",encoding="utf8")
print(f"files={len(out['files'])} matches={len(out['matches'])} errors={len(out['errors'])}")
for row in out["matches"]:
    if not isinstance(row["value"],(dict,list)) and not isinstance(row["value"],str):
        print(row["source"],row["path"],repr(row["value"]))
