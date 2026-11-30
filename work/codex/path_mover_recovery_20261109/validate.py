"""Reconcile recovery artifacts and frozen-build regression evidence."""
from collections import Counter
from hashlib import sha256
import json
import math
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def main():
    snapshot = HERE / 'snapshot/src'
    expected = dict(line.split('  ', 1)[::-1] for line in (HERE / 'source-manifest.sha256').read_text().splitlines())
    changed = []
    for rel, original in expected.items():
        frozen = snapshot / rel
        current = ROOT / 'src' / rel
        if digest(frozen).upper() != original or not current.is_file() or digest(current).upper() != original:
            changed.append(rel)
    added = sorted(str(path.relative_to(ROOT / 'src')) for path in (ROOT / 'src').rglob('*')
                   if path.is_file() and str(path.relative_to(ROOT / 'src')) not in expected)
    tests = re.findall(r'^def (test_\w+)\(', (snapshot / 'tests/run_runtime_tests.py').read_text(), re.M)
    results = {}
    for log in ('runtime-suite', 'runtime-part3', 'runtime-part4', 'scenario-reruns'):
        for verdict, name in re.findall(r'^(PASS|FAIL) (test_\w+)', (HERE / (log + '.log')).read_text(), re.M):
            results.setdefault(name, []).append(dict(log=log, verdict=verdict))
    missing = sorted(set(tests) - results.keys())
    totals = Counter(history[-1]['verdict'] for history in results.values())
    corpus = json.loads((HERE / 'output/preserved_corpus.json').read_text())
    native_groups = {}
    for filename, expected_count in (('native_checks', 94), ('gate_checks', 32), ('circuit_checks', 25), ('bullet_checks', 30)):
        native = json.loads((HERE / ('output/' + filename + '.json')).read_text())
        assert native['image_sha256'] == '67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa'
        assert len(native['cases']) == expected_count and all(
            math.isclose(row['actual'], row['expected'], rel_tol=1e-6, abs_tol=1e-5) for row in native['cases'])
        native_groups[filename] = expected_count
    assert corpus['passed'] and corpus['counts']['source_hashes_unchanged'] == 1241
    assert len(corpus['binary_reference_checks']) == 5 and all(row['unchanged'] for row in corpus['binary_reference_checks'])
    assert not changed and not added and not missing
    assert totals == {'PASS': 95, 'FAIL': 2}, totals
    diagnostics = re.findall(r'^(PASS|FAIL) (test_\w+)', (HERE / 'rechecked-assertions.log').read_text(), re.M)
    assert diagnostics == [('PASS', 'test_stage_gimmicks_and_gate_opens'),
                           ('PASS', 'test_asset_pipeline_edits_every_family_in_game')]
    report = dict(source_snapshot_unchanged=True, current_source_matches_snapshot=True,
                  source_file_count=len(expected), executable_sha256=digest(HERE / 'build-msvc/Release/hwrt.exe'),
                  native_cases=sum(native_groups.values()), native_groups=native_groups,
                  original_inputs_unchanged=1241, original_binaries_unchanged=5,
                  runtime_unique_cases=len(results), runtime_latest=dict(totals), runtime_missing=missing,
                  runtime_results=results, original_suite_green=False,
                  diagnostic_expectation_checks=[name for _, name in diagnostics],
                  artifact_sha256={str(path.relative_to(HERE)): digest(path) for path in (
                      HERE / 'native_checks.py', HERE / 'gate_checks.py', HERE / 'circuit_checks.py',
                      HERE / 'bullet_checks.py', HERE / 'corpus.py', HERE / 'mtf_probe.py',
                      HERE / 'output/native_checks.json', HERE / 'output/gate_checks.json',
                      HERE / 'output/circuit_checks.json', HERE / 'output/bullet_checks.json', HERE / 'output/corpus.json',
                      HERE / 'output/preserved_corpus.json', HERE / 'output/mtf_geometry.json')})
    (HERE / 'output/validation.json').write_text(json.dumps(report, indent=2) + '\n', 'utf-8')
    print('Native checks 181/181; preserved originals 1241/1241 and 5/5; source snapshot matches current source')
    print('All 97 runtime cases exercised; latest outcomes 95 pass, 2 fail; diagnostic expectation checks 2 pass')


if __name__ == '__main__':
    main()
