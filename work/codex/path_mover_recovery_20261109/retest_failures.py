"""Rerun failed scenarios sequentially and retain every child process output."""
from hashlib import sha256
import json
from pathlib import Path
import sys
import traceback

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
driver = HERE / 'snapshot/src/tests/run_runtime_tests.py'
current = ROOT / 'src/tests/run_runtime_tests.py'
assert driver.read_bytes() == current.read_bytes(), 'Current tests differ from frozen snapshot'
namespace = {'__name__': '_frozen_tests', '__file__': str(current)}
exec(compile(driver.read_bytes(), str(driver), 'exec'), namespace)
namespace['EXE'] = HERE / 'build-msvc/Release/hwrt.exe'
original_run = namespace['run']
destination = HERE / 'output/scenario_reruns'
destination.mkdir(exist_ok=True)
calls = []


def recording_run(*args):
    process = original_run(*args)
    number = len(calls)
    calls.append(dict(args=list(map(str, args)), returncode=process.returncode))
    (destination / f'{number:03d}.stdout.txt').write_text(process.stdout, 'utf-8')
    (destination / f'{number:03d}.stderr.txt').write_text(process.stderr, 'utf-8')
    return process


namespace['run'] = recording_run
results = []
for name in ('test_tutorial_lesson2_completes', 'test_ui_end_to_end_skirmish_flow'):
    try:
        namespace[name]()
        results.append(dict(name=name, passed=True))
        print('PASS', name, flush=True)
    except Exception:
        error = traceback.format_exc()
        (destination / (name + '.error.txt')).write_text(error, 'utf-8')
        results.append(dict(name=name, passed=False, error=error))
        print('FAIL', name, error[-1600:], flush=True)
    (destination / 'result.json').write_text(json.dumps(dict(results=results, calls=calls,
        driver_sha256=sha256(driver.read_bytes()).hexdigest()), indent=2) + '\n', 'utf-8')
sys.exit(any(not row['passed'] for row in results))
