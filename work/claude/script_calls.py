"""S0: functions scripts call but never define -> candidate native (engine) API; check presence in exe."""
import re, sys, json, collections
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]; sys.path[:0] = [str(ROOT), str(ROOT / "work/claude")]
from bfbr_decode import decode_bfbr
import bres
texts = {}
for p in (ROOT / "Data").rglob("*.nut"):
    texts[p.relative_to(ROOT).as_posix()] = decode_bfbr(p.read_bytes(), recover_adler=True)
for p in list((ROOT / "Data/campaign").rglob("*.bres")) + list((ROOT / "Data/stage").rglob("*.bres")):
    d = decode_bfbr(p.read_bytes(), recover_adler=True)
    if b".nut" not in d: continue
    for n, c, s, f, fb in bres.files(bres.parse(d)):
        if n.endswith(".nut"): texts[p.relative_to(ROOT).as_posix() + "#" + n] = fb[:s]
def strip(t):
    t = re.sub(rb"/\*.*?\*/", b" ", t, flags=re.S); t = re.sub(rb"//[^\n]*", b" ", t)
    return re.sub(rb'"(?:\\.|[^"\\])*"', b'""', t)
defined, called, files_using = set(), collections.Counter(), collections.defaultdict(set)
for k, t in texts.items():
    s = strip(t)
    defined |= set(re.findall(rb"\bfunction\s+(?:[A-Za-z_]\w*::)?([A-Za-z_]\w*)", s))
    defined |= set(re.findall(rb"\b([A-Za-z_]\w*)\s*(?:<-|=)\s*function\b", s))
    defined |= set(re.findall(rb"\bclass\s+([A-Za-z_]\w*)", s))
    for m in re.finditer(rb"(?<![\.\w])([A-Za-z_]\w*)\s*\(", s):
        called[m.group(1)] += 1; files_using[m.group(1)].add(k)
KW = {b"if", b"while", b"for", b"foreach", b"switch", b"function", b"return", b"catch", b"typeof", b"resume", b"local", b"delete", b"in", b"base", b"this"}
ext = {n: c for n, c in called.items() if n not in defined and n not in KW}
exe = (ROOT / "HappyWars.exe").read_bytes()
present = {n.decode(): (b"\0" + n + b"\0" in exe) for n in ext}
mem = collections.Counter()
for t in texts.values():
    for m in re.finditer(rb"\b([A-Z]\w*)\.([A-Za-z_]\w*)\s*\(", strip(t)): mem[(m.group(1) + b"." + m.group(2)).decode()] += 1
out = {"scripts": len(texts), "defined_functions": len(defined), "external_free_calls": len(ext),
       "external_found_as_exe_string": sum(present.values()),
       "top_external": [(n.decode(), c, len(files_using[n]), present[n.decode()]) for n, c in sorted(ext.items(), key=lambda x: -x[1])[:60]],
       "top_member_calls": mem.most_common(40)}
(ROOT / "work/claude/script_calls.json").write_text(json.dumps({**out, "all_external": sorted(n.decode() for n in ext),
                                                                  "present_in_exe": present}, indent=1))
print(json.dumps(out, indent=0)[:9000])
