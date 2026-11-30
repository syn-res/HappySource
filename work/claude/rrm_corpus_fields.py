"""Tabulate .rrm header fields over the whole corpus to test layout hypotheses."""
import collections
import json
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres  # noqa: E402
from bfbr_decode import decode_bfbr  # noqa: E402

MAGIC = 0x0132B421
stats = collections.defaultdict(collections.Counter)
samples = {}
n = 0
for src in sorted((ROOT / "Data").rglob("*.bres")):
    raw = decode_bfbr(src.read_bytes(), recover_adler=True)
    if b".rrm" not in raw:
        continue
    for name, cmd, size, _, fb in bres.files(bres.parse(raw)):
        if not name.endswith(".rrm"):
            continue
        d = fb[:size]
        u = lambda o: struct.unpack_from("<I", d, o)[0]
        n += 1
        stats["magic0"][u(0) == MAGIC] += 1
        stats["base140"][hex(u(140))] += 1
        stats["count144"][u(144)] += 1
        stats["size148_eq_len"][u(148) == len(d)] += 1
        stats["f152"][u(152)] += 1
        stats["f156"][u(156)] += 1
        stats["magic160"][u(160) == MAGIC] += 1
        stats["objcount164"][u(164)] += 1
        stats["idx176"][hex(u(176))] += 1
        stats["f184_188"][(u(184), u(188))] += 1
        nobj = u(164)
        key = (nobj, u(172) != 0)
        samples.setdefault(f"objs={nobj} skel={u(172) != 0}", f"{src.relative_to(ROOT).as_posix()}#{name}")
        if n % 500 == 0:
            print(n, file=sys.stderr)
out = {"rrm_files": n, **{k: {str(a): b for a, b in v.most_common(12)} for k, v in stats.items()},
       "samples": samples}
(HERE / "rrm_corpus_fields.json").write_text(json.dumps(out, indent=1))
print(json.dumps(out, indent=1))
