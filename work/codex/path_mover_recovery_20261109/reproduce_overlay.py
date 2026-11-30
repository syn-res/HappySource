"""Reproduce the GPT-only portion of the asset family test in isolation."""
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / 'src/tools'))
import asset_pipeline as pipeline


def main():
    rel = Path('stage/mini/sligB.bres')
    source = ROOT / 'Data' / rel
    exe = HERE / 'build-msvc/Release/hwrt.exe'
    with TemporaryDirectory(dir=HERE) as temp:
        temp = Path(temp)
        work = temp / 'edit'
        pipeline.bres_tool.extract(pipeline.bres_tool.load_bres(source), work / 'files')
        paths = pipeline.export_paths(work)
        edit = work / 'paths/gligB_raftpath.gpt.json'
        route = json.loads(edit.read_text('utf-8'))
        points = next(p for p in route['paths'] if p['name'] == 'glig_raftpath01')['points']
        points[:] = [[x + 1000, y, z] for x, y, z in points[:1] + points[2:]]
        edit.write_text(json.dumps(route), 'utf-8')
        pipeline.apply_paths(work, {'paths': paths})
        overlay = temp / 'overlay'
        target = overlay / rel
        target.parent.mkdir(parents=True)
        target.write_bytes(pipeline.encode_bfbr(pipeline.bres_tool.pack(work / 'files')))
        process = subprocess.run([os.fspath(exe), os.fspath(source), '--play', '--size', '160x120',
                                  '--screenshot', os.fspath(temp / 'shot.bmp'),
                                  '--test-movers', '0', '--data-overlay', os.fspath(overlay)],
                                 cwd=ROOT, capture_output=True, text=True, errors='replace', timeout=90)
        (HERE / 'gpt-overlay-runtime.log').write_text(process.stdout + process.stderr, 'utf-8')
        assert process.returncode == 0, process.stderr
        start = next(s for s in process.stdout.splitlines() if 'path mover Raft gligAboat_001' in s)
        assert '(154 points)' in start and '(9099, -110, 6659)' in start, start
        print(start.strip())


if __name__ == '__main__':
    main()
