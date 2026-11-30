"""Count DDS pixel formats, sizes and mip/cube flags across the corpus."""
import collections, json, struct, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent; ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE)]
import bres
from bfbr_decode import decode_bfbr
fmt = collections.Counter(); caps = collections.Counter(); n = 0
for src in sorted((ROOT / "Data").rglob("*.bres")):
    raw = decode_bfbr(src.read_bytes(), recover_adler=True)
    if b"DDS " not in raw: continue
    for name, cmd, size, _, fb in bres.files(bres.parse(raw)):
        if not fb.startswith(b"DDS "): continue
        n += 1
        h, w, mips = struct.unpack_from("<3I", fb, 12)[0], struct.unpack_from("<I", fb, 16)[0], struct.unpack_from("<I", fb, 28)[0]
        pf_flags, fourcc, bits = struct.unpack_from("<I4sI", fb, 80)
        masks = struct.unpack_from("<4I", fb, 92)
        caps2 = struct.unpack_from("<I", fb, 112)[0]
        key = fourcc.decode("latin1") if pf_flags & 4 else f"rgb{bits} {'/'.join(hex(m) for m in masks)}"
        fmt[key] += 1
        caps[("cube" if caps2 & 0x200 else "2d", "mips" if mips > 1 else "nomip")] += 1
out = {"dds": n, "formats": fmt.most_common(), "kinds": [[list(k), v] for k, v in caps.most_common()]}
(HERE / "dds_survey.json").write_text(json.dumps(out, indent=1)); print(json.dumps(out))
