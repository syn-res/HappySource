"""S0: Squirrel native binding names in HappyWars.exe vs identifiers used by decoded scripts."""
import re, sys, json, collections
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]; sys.path[:0] = [str(ROOT), str(ROOT / "work/claude")]
from bfbr_decode import decode_bfbr
import bres
exe = (ROOT / "HappyWars.exe").read_bytes()
pdb = re.search(rb"D:.jenkins[^\0]+", exe).group().decode("latin1")
binds = sorted({m.group(1).decode() for m in re.finditer(rb"\0_([A-Za-z][A-Za-z0-9_]{2,})@(\d+)\0", exe)})
names = set(binds)
# script sources: loose .nut plus .nut embedded in BRES
texts = {}
for p in (ROOT / "Data").rglob("*.nut"):
    texts[p.relative_to(ROOT).as_posix()] = decode_bfbr(p.read_bytes(), recover_adler=True)
for p in list((ROOT / "Data/campaign").rglob("*.bres")) + list((ROOT / "Data/stage").rglob("*.bres")):
    d = decode_bfbr(p.read_bytes(), recover_adler=True)
    if b".nut" not in d: continue
    for n, c, s, f, fb in bres.files(bres.parse(d)):
        if n.endswith(".nut"): texts[p.relative_to(ROOT).as_posix() + "#" + n] = fb[:s]
used = collections.Counter()
for t in texts.values():
    for ident in set(re.findall(rb"[A-Za-z_][A-Za-z0-9_]+", t)):
        i = ident.decode()
        if i in names: used[i] += 1
prefix = collections.Counter(re.match(r"[A-Z][a-z]+", b).group() if re.match(r"[A-Z][a-z]+", b) else b[:6] for b in binds)
out = {"pdb_path": pdb, "binding_count": len(binds), "scripts_scanned": len(texts),
       "bindings_used_by_scripts": len(used), "binding_prefixes": prefix.most_common(30),
       "top_used": used.most_common(25), "sample_bindings": binds[:40]}
(ROOT / "work/claude/script_bindings.json").write_text(json.dumps({**out, "all_bindings": binds, "used": used}, indent=1))
print(json.dumps(out, indent=1))
