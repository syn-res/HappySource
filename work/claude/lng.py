"""Parse Happy Wars .lng localization tables (UI string source for the rebuilt UI).

Layout (little-endian): 0x20 language name; 0x40 entry count N, 0x44 key-pool offset,
0x48 value-pool offset (both relative to 0x20); 0x50 N x (key offset, value offset).
Keys are ASCII NUL-terminated (byte offsets); values are UTF-16LE NUL-terminated
(offsets in code units). Keys can repeat, so entries keep file order.

Usage: python lng.py OUT_DIR   exports every .lng in build/assets/lang* to JSON.
"""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import bres  # noqa: E402


def parse(d: bytes) -> tuple[str, list[tuple[str, str]]]:
    lang = d[0x20:0x40].split(b"\0", 1)[0].decode("ascii")
    n, keys_rel, vals_rel = struct.unpack_from("<3I", d, 0x40)
    keys_at, vals_at = 0x20 + keys_rel, 0x20 + vals_rel  # pool offsets are relative to 0x20
    key_bytes = vals_at - keys_at
    if 0x50 + 8 * n > keys_at or keys_at > vals_at or vals_at > len(d):
        raise ValueError("pools overrun file")
    out = []
    for i in range(n):
        k, v = struct.unpack_from("<2I", d, 0x50 + 8 * i)
        if k >= key_bytes:
            raise ValueError(f"key offset {k} out of range")
        kend = d.index(b"\0", keys_at + k)
        key = d[keys_at + k:kend].decode("ascii")
        start = vals_at + 2 * v
        end = start
        while d[end:end + 2] != b"\0\0":
            end += 2
            if end >= len(d):
                raise ValueError("unterminated value")
        out.append((key, d[start:end].decode("utf-16-le")))
    return lang, out


def main() -> int:
    out_dir = Path(sys.argv[1])
    out_dir.mkdir(parents=True, exist_ok=True)
    total = 0
    for src in sorted((ROOT / "build/assets").glob("lang*/*.bres")):
        for name, _cmd, size, _f, fb in bres.files(bres.parse(src.read_bytes())):
            if not name.endswith(".lng"):
                continue
            lang, table = parse(fb[:size])
            (out_dir / f"{src.parent.name}__{src.stem}__{Path(name).stem}.json").write_text(
                json.dumps({"source": f"{src.parent.name}/{src.name}#{name}", "language": lang,
                            "entries": table}, ensure_ascii=False, indent=1), encoding="utf-8")
            total += len(table)
            keys = [k for k, _ in table]
            dups = len(keys) - len(set(keys))
            conflicting = len({k for k, v in table if len({v2 for k2, v2 in table if k2 == k}) > 1}) if dups else 0
            print(f"{src.parent.name}/{name}: {lang}, {len(table)} strings, {dups} repeated keys ({conflicting} with different text)")
    print(f"total strings: {total}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
