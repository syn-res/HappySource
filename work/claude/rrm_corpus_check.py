"""Run rrm.parse over every .rrm; report failures and field statistics."""
import collections
import json
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres  # noqa: E402
import rrm  # noqa: E402
from bfbr_decode import decode_bfbr  # noqa: E402

ok, fails = 0, []
stats = collections.defaultdict(collections.Counter)
for src in sorted((ROOT / "Data").rglob("*.bres")):
    raw = decode_bfbr(src.read_bytes(), recover_adler=True)
    if b".rrm" not in raw:
        continue
    for name, cmd, size, _, fb in bres.files(bres.parse(raw)):
        if not name.endswith(".rrm"):
            continue
        d = fb[:size]
        key = f"{src.relative_to(ROOT).as_posix()}#{name}"
        try:
            mdl = rrm.parse(d)
        except Exception as e:
            fails.append(f"{key}: {e}")
            continue
        ok += 1
        stats["streams"][",".join(sorted(mdl.streams))] += 1
        stats["submeshes"][len(mdl.submeshes)] += 1
        stats["materials"][len(mdl.materials)] += 1
        stats["tri_list_divisible"][len(mdl.indices) % 3 == 0] += 1
        total = sum(s[3] for s in mdl.submeshes)
        contiguous = all(mdl.submeshes[i][2] == sum(x[3] for x in mdl.submeshes[:i]) for i in range(len(mdl.submeshes)))
        stats["submesh_contiguous"][contiguous] += 1
        stats["submesh_field1"][",".join(sorted({str(x[1]) for x in mdl.submeshes}))] += 1
        stats["empty_texture_names"][sum(not t["texture"] for t in mdl.materials)] += 1
        stats["submesh_counts_sum_to_indices"][total == len(mdl.indices)] += 1
        m = struct.unpack_from("<I", d, 0x8C)[0]
        stats["mat_stride"][(len(d) - (m + struct.unpack_from("<I", d, m + 0x80)[0])) //
                            max(1, len(mdl.materials))] += 1
        stats["tex_ext"][",".join(sorted({t["texture"].rsplit(".", 1)[-1] for t in mdl.materials}))] += 1
res = {"parsed": ok, "failed": len(fails), "failures": fails[:20],
       **{k: {str(a): b for a, b in v.most_common(10)} for k, v in stats.items()}}
(HERE / "rrm_corpus_check.json").write_text(json.dumps(res, indent=1))
print(json.dumps(res, indent=1))
