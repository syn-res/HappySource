"""Run Dress-Up evidence checks and verify recorded original-resource hashes."""
from contextlib import redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import unittest

import extract_contract
import native_checks
import recover


def digest(path):
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    out = recover.HERE / "output"
    out.mkdir(exist_ok=True)
    image = recover.resolver.Image()
    # Check original bytes before executing any emulated checks.
    audit = json.loads((recover.ROOT / "docs/EDITABILITY_AUDIT.json").read_text("utf-8"))
    changes = [row["path"] for row in audit["data_source_manifest"]
               if digest(recover.ROOT / row["path"]) != row["source_sha256"]]
    changes += [row["path"] for row in audit["binary_reference"]
                if digest(recover.ROOT / row["path"]) != row["sha256"]]
    stream = io.StringIO()
    suite = unittest.defaultTestLoader.discover(str(recover.HERE), pattern="test_*.py")
    result = unittest.TextTestRunner(stream=stream, verbosity=2).run(suite)
    (out / "tests.log").write_text(stream.getvalue(), "utf-8")
    with redirect_stdout(stream):
        extract_contract.main()
        native_checks.main()
    (out / "validation.log").write_text(stream.getvalue(), "utf-8")
    native = json.loads((out / "native_execution.json").read_text("utf-8"))
    movie_evidence = []
    for folder, block in (("as_Item_Equipment", "block_063.txt"), ("as_Item_Equipment", "block_085.txt"),
                          ("as_Item_Equipment", "block_089.txt"), ("as_Item_Equipment", "block_094.txt"),
                          ("as_Item_Equipment", "block_096.txt"), ("as_custom", "block_087.txt"),
                          ("as_equip", "block_048.txt")):
        path = recover.ROOT / "work/claude/goal/dressup" / folder / block
        movie_evidence.append(dict(path=path.relative_to(recover.ROOT).as_posix(), sha256=digest(path)))
    report = dict(image_sha256=image.sha256, static_tests=result.testsRun,
                  failures=len(result.failures), errors=len(result.errors),
                  bounded_native_cases=native["passed"],
                  data_files_checked=len(audit["data_source_manifest"]),
                  reference_binaries_checked=len(audit["binary_reference"]),
                  original_hash_failures=changes,
                  tool_hashes={path.name: digest(path) for path in recover.HERE.glob("*.py")},
                  movie_evidence=movie_evidence,
                  passed=result.wasSuccessful() and not changes,
                  scope="Static recovery and bounded native item-writer execution with explicit service stubs; no runtime integration or visual proof.")
    (out / "validation.json").write_text(json.dumps(report, indent=2) + "\n", "utf-8")
    print(json.dumps({k: v for k, v in report.items() if k not in ("tool_hashes", "movie_evidence")}, indent=2))
    raise SystemExit(0 if report["passed"] else 1)


if __name__ == "__main__":
    main()
