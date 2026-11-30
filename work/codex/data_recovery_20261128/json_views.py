"""Build checked UTF-8 JSON views from the recovered Data directory."""

from argparse import ArgumentParser
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import sys

TASK = Path(__file__).resolve().parent
sys.path.insert(0, str(TASK.parents[2]))
from bfbr_decode import strict_json, strip_json_comments
from recover import publish


def parse_members(text):
    """Compare objects as ordered pairs and numbers as their literal tokens."""
    repeated = Counter()

    def object_pairs(pairs):
        seen = set()
        for key, _ in pairs:
            if key in seen:
                repeated[key] += 1
            seen.add(key)
        return tuple(pairs)

    def invalid_constant(token):
        raise ValueError(f"Non-JSON numeric constant {token}")

    tree = json.loads(text, object_pairs_hook=object_pairs, parse_int=str.encode,
                      parse_float=str.encode, parse_constant=invalid_constant)
    return tree, repeated


def export_views(mirror, output):
    recovered = json.loads((mirror.parent / "manifest.json").read_bytes())
    sources = {Path(row["path"]): row["output_sha256"] for row in recovered["entries"]
               if Path(row["path"]).suffix.lower() in (".json", ".zson")}
    actual_sources = {p.relative_to(mirror) for p in mirror.rglob("*")
                      if p.is_file() and p.suffix.lower() in (".json", ".zson")}
    if not sources or actual_sources != sources.keys():
        raise ValueError("Loose JSON sources differ from the recovery manifest")
    view_root = output / "JSON-UTF8"
    if mirror.is_relative_to(view_root) or view_root.is_relative_to(mirror):
        raise ValueError("JSON view directory overlaps the recovered source directory")

    files = []
    paths = set()
    encodings = Counter()
    methods = Counter()
    for relative, source_hash in sorted(sources.items()):
        source = mirror / relative
        dest = relative
        if source.suffix.lower() == ".zson":
            dest = relative.with_suffix(relative.suffix + ".json")
        if dest in paths:
            raise ValueError(f"Conflicting JSON output name {dest}")
        paths.add(dest)

        raw = source.read_bytes()
        if sha256(raw).hexdigest() != source_hash:
            raise ValueError(f"Recovered source differs from the manifest: {relative}")
        normalized = strict_json(raw, return_metadata=True)
        stripped = strip_json_comments(raw.decode(normalized.source_encoding))
        original_tree, repeated = parse_members(stripped)
        candidate = normalized.data
        method = normalized.formatting
        digest = sha256(candidate).hexdigest()
        publish(view_root / dest, candidate, digest)
        saved = (view_root / dest).read_bytes()
        if parse_members(saved.decode("utf-8"))[0] != original_tree:
            raise ValueError(f"Saved JSON differs from recovered source: {relative}")
        encodings[normalized.source_encoding] += 1
        methods[method] += 1
        files.append({
            "source": relative.as_posix(), "source_encoding": normalized.source_encoding,
            "source_sha256": source_hash,
            "view": dest.as_posix(), "view_sha256": digest,
            "view_bytes": len(saved), "formatting": method, "repeated_members": dict(repeated),
        })

    actual = {p.relative_to(view_root) for p in view_root.rglob("*") if p.is_file()}
    if actual != paths:
        raise ValueError(f"Unexpected file set in {view_root}")
    summary = {
        "files_verified": len(files),
        "files_with_repeated_members": sum(bool(f["repeated_members"]) for f in files),
        "repeated_member_occurrences": sum(sum(f["repeated_members"].values()) for f in files),
        "source_encoding_counts": dict(encodings), "formatting_counts": dict(methods),
    }
    manifest = json.dumps({"summary": summary, "files": files}, ensure_ascii=False, indent=2)
    data = (manifest + "\n").encode("utf-8")
    publish(output / "json_views_manifest.json", data, sha256(data).hexdigest())
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("mirror", type=Path, help="recovered Data directory")
    parser.add_argument("--output", type=Path, default=TASK, help="parent of JSON-UTF8")
    args = parser.parse_args()
    export_views(args.mirror.resolve(), args.output.resolve())
