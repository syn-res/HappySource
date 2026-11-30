"""Verify the actual artifacts produced by the documented extraction commands."""
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SMOKE = HERE / 'smoke'
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr

checks = {}


def check(name, value):
    assert value, name
    checks[name] = True


preserved = json.loads((SMOKE / 'output/preserved_corpus.json').read_text('utf-8'))
check('full_original_corpus_preserved', preserved['passed'] and preserved['counts']['source_hashes_unchanged'] == 1241
      and all(row['unchanged'] for row in preserved['binary_reference_checks']))
check('exact_source_decode', (SMOKE / 'common.source.json').read_bytes() == decode_bfbr(
    (ROOT / 'Data/json/gimmick/gimmick_common.json').read_bytes()))
check('derived_json_parses', json.loads((SMOKE / 'common.view.json').read_text('utf-8')) == {'start': []})
check('explicit_recovery_matches', (SMOKE / 'easter.source.json').read_bytes() == decode_bfbr(
    (ROOT / 'Data/json/stagedeco/easter/scloP_stage_gimmick.json').read_bytes(), recover_adler=True))
check('stage_export_import_exact_payload', decode_bfbr((SMOKE / 'overlay/stage/mini/sligB.bres').read_bytes()) ==
      decode_bfbr((ROOT / 'Data/stage/mini/sligB.bres').read_bytes()))
check('raw_container_pack_byte_identical', (SMOKE / 'gate.decoded.bres').read_bytes() ==
      decode_bfbr((ROOT / 'Data/gimmick/ggat01.bres').read_bytes()))
check('isolated_inventory_matches_historical_inventory', (SMOKE / 'output/corpus.json').read_bytes() ==
      (ROOT / 'work/codex/path_mover_recovery_20261109/output/corpus.json').read_bytes())
for name, count in (('raft_cfg', 33), ('raft_single', 33), ('effect_factory', 3681)):
    doc = json.loads((SMOKE / f'output/{name}.json').read_text('utf-8'))
    check(name + '_correct_image_and_trace', doc['image_sha256'] ==
          '67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa'
          and doc['traces'][0]['instruction_count'] == count)
xrefs = json.loads((SMOKE / 'output/smoke_xrefs.json').read_text('utf-8'))
check('expected_string_consumer', any(row['rva'] == 0x58964c for location in xrefs['strings'][0]['locations']
                                    for row in location['xrefs']))
rejected = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/hw_recover.py'), 'corpus',
                           '--work-dir', str(ROOT / 'Data')], cwd=ROOT, capture_output=True, text=True)
check('reject_original_directory_as_output', rejected.returncode == 2 and
      '--work-dir must be a task directory' in rejected.stderr)
report = dict(checks=checks, count=len(checks), launcher_sha256=sha256((ROOT / 'tools/hw_recover.py').read_bytes()).hexdigest(),
              guide_sha256=sha256((ROOT / 'docs/DATA_EXTRACTION_GUIDE.md').read_bytes()).hexdigest(),
              runtime_suite_run=False, original_client_run=False)
(HERE / 'validation.json').write_text(json.dumps(report, indent=2) + '\n', 'utf-8')
print(f'{len(checks)}/{len(checks)} extraction artifact checks passed; original client and runtime suite not run')
