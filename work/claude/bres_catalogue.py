"""Catalogue all BFBR .bres files: structure checks, inventory, no-change rebuild.

Originals are only read. Writes work/claude/bres_catalogue.json.
"""
import collections
import hashlib
import json
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(HERE))
from bfbr_decode import decode_bfbr  # noqa: E402
import bres  # noqa: E402


def magic(b: bytes) -> str:
    head = b[:4]
    if head == b"DDS ":
        return "DDS"
    if head[:3] == b"\xef\xbb\xbf":
        return "utf8-bom-text"
    if b[:2] in (b"//", b"/*") or b[:1] in (b"{", b"["):
        return "text"
    if len(head) == 4 and all(32 <= x < 127 for x in head):
        return head.decode()
    return head.hex()


def tag(c) -> str:
    return c.tag.decode("latin1").strip()


def walk_tags(c, path, paths, misalign):
    p = path + "/" + tag(c)
    paths[p] += 1
    if not c.is_container and len(c.data) % 4:
        misalign[p] += 1
    for ch in c.children or []:
        walk_tags(ch, p, paths, misalign)


def main():
    t0 = time.time()
    paths, misalign = collections.Counter(), collections.Counter()
    ps_keys, pi_keys = collections.Counter(), collections.Counter()
    cmd_ext, ext_magic = collections.Counter(), collections.Counter()
    aset_props, file_layouts = collections.Counter(), collections.Counter()
    info_values, dir_cmd = collections.Counter(), collections.Counter()
    per_file, failures, size_mismatch = [], [], []
    for src in sorted((ROOT / "Data").rglob("*.bres")):
        rel = src.relative_to(ROOT).as_posix()
        try:
            data = decode_bfbr(src.read_bytes(), recover_adler=True)
            root = bres.parse(data)
            rebuilt = bres.build(root)
        except Exception as e:
            failures.append({"path": rel, "error": f"{type(e).__name__}: {e}"})
            continue
        walk_tags(root, "", paths, misalign)
        for info in root.find(b"INFO"):
            info_values[info.data.hex()] += 1
        asets = root.find(b"ASET")
        for aset in asets:
            for c in aset.children:
                if c.tag in (b"PS  ", b"PI  "):
                    aset_props[f"{tag(c)}:{c.data.partition(b'\0')[0].decode('latin1')}"] += 1
        entries = []
        for name, cmd, size, f, fb in bres.files(root):
            file_layouts[" ".join(tag(ch) for ch in f.children)] += 1
            for ch in f.children:
                if ch.tag in (b"PS  ", b"PI  "):
                    k = ch.data.partition(b"\0")[0].decode("latin1")
                    (ps_keys if ch.tag == b"PS  " else pi_keys)[k] += 1
            ext = name.rsplit(".", 1)[-1].lower() if name and "." in name else "(none)"
            cmd_ext[f"{cmd} | .{ext}"] += 1
            dir_cmd[f"{rel.split('/')[1]} -> {cmd}"] += 1
            if fb is not None:
                ext_magic[f".{ext} | {magic(fb)}"] += 1
                if size is not None and size != len(fb):
                    size_mismatch.append({"path": rel, "name": name,
                                          "size_prop": size, "fb": len(fb)})
            entries.append({
                "name": name, "cmd": cmd,
                "bytes": len(fb) if fb is not None else None,
                "sha256": hashlib.sha256(fb).hexdigest() if fb is not None else None,
            })
        per_file.append({
            "path": rel,
            "decoded_bytes": len(data),
            "decoded_sha256": hashlib.sha256(data).hexdigest(),
            "rebuild_identical": rebuilt == data,
            "aset_name": bres.ps_value(asets[0].prop("name") or b"") if asets else None,
            "entries": entries,
        })
    result = {
        "generated_by": "work/claude/bres_catalogue.py",
        "bres_files": len(per_file) + len(failures),
        "parsed": len(per_file),
        "failures": failures,
        "rebuild_identical": sum(p["rebuild_identical"] for p in per_file),
        "total_entries": sum(len(p["entries"]) for p in per_file),
        "fb_size_mismatches": size_mismatch,
        "info_values": info_values,
        "tag_paths": dict(paths.most_common()),
        "leaf_payloads_not_multiple_of_4": dict(misalign),
        "aset_props": aset_props,
        "file_child_layouts": dict(file_layouts.most_common()),
        "file_ps_keys": ps_keys,
        "file_pi_keys": pi_keys,
        "cmd_and_extension": dict(cmd_ext.most_common()),
        "extension_and_magic": dict(ext_magic.most_common()),
        "data_dir_to_cmd": dict(dir_cmd.most_common()),
        "seconds": round(time.time() - t0, 1),
        "files": per_file,
    }
    (HERE / "bres_catalogue.json").write_text(
        json.dumps(result, indent=1, ensure_ascii=False), encoding="utf-8")
    print(json.dumps({k: v for k, v in result.items() if k != "files"},
                     indent=1, ensure_ascii=False))


main()
