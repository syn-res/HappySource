"""Compact dump of an action JSON (json/action/*.json): one line per action listing its commands.
Usage: actions.py player_warrior [action-substring]"""
import json
import sys
from pathlib import Path
HERE = Path(__file__).resolve().parent; ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
from bfbr_decode import decode_bfbr, strip_json_comments
sys.stdout.reconfigure(encoding="utf-8", errors="replace")


def load(path):
    raw = decode_bfbr(Path(path).read_bytes(), recover_adler=True)
    for enc in ("utf-8-sig", "cp932"):
        try:
            return json.loads(strip_json_comments(raw.decode(enc)))
        except (UnicodeDecodeError, json.JSONDecodeError):
            pass


def short(cmd):
    c = cmd["@class"].split("::")[-1]
    args = ",".join(f"{k.rstrip('_')}={v}" for k, v in cmd.items() if k != "@class")
    return f"{c}({args})" if args else c


if __name__ == "__main__":
    j = load(ROOT / "Data/json/action" / f"{sys.argv[1]}.json")
    flt = sys.argv[2] if len(sys.argv) > 2 else ""
    for name, cmds in j.items():
        if flt in name:
            print(f"{name}: " + " ".join(short(c) for c in cmds) if isinstance(cmds, list) else f"{name}: {cmds}")
