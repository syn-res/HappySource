"""Run existing read-only Happy Wars recovery tools with a chosen output directory.

Examples (from the project root):
  python -B tools/hw_recover.py inspect --work-dir work/claude/research --strings H_Circuit_Damage
  python -B tools/hw_recover.py cfg --work-dir work/claude/research --entry 0x5d4750 --label raft_rate
  python -B tools/hw_recover.py corpus --work-dir work/claude/research
  python -B tools/hw_recover.py preserve --work-dir work/claude/research

Existing libraries and the canonical image are read only. Reports are written
under WORKDIR/output. This launcher does not patch or execute the game client.
"""
from __future__ import annotations

import argparse
from hashlib import sha256
import importlib
import importlib.util
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True


def load_script(relative: str, name: str):
    path = ROOT / relative
    sys.path.insert(0, str(path.parent))
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def native_explorer():
    return load_script('work/codex/hud_recovery/recover.py', '_hw_shared_explorer')


def trace(command: str, work: Path, arguments: list[str]) -> int:
    parser = argparse.ArgumentParser(description='Address-preserving original-x86 trace; outputs are JSON and ASM.')
    parser.add_argument('--entry', action='append', required=True, type=lambda value: int(value, 0))
    parser.add_argument('--label', default='recovery')
    parser.add_argument('--limit', type=int, default=3500)
    parser.add_argument('--jump-tables', action='store_true')
    parser.add_argument('--follow-calls', type=int, default=0)
    args = parser.parse_args(arguments)
    if not re.fullmatch('[a-z0-9_]+', args.label):
        parser.error('--label must contain only lowercase letters, digits and underscores')
    if args.limit < 1 or not 0 <= args.follow_calls <= 8:
        parser.error('--limit must be positive and --follow-calls must be between 0 and 8')
    resolver = native_explorer().resolver
    image = resolver.Image()
    entries = [image.rva(value) for value in args.entry]
    if any(not image.executable(entry) for entry in entries):
        parser.error('Every entry must be raw-backed executable code in the canonical image')
    enhanced = args.jump_tables or args.follow_calls > 0
    if enhanced:
        engine = importlib.import_module('advanced')
        traces = [engine.walk(image, entry, args.limit, cfg=command == 'cfg',
                              call_depth=args.follow_calls, jump_tables=args.jump_tables) for entry in entries]
    else:
        traces = [resolver.walk(image, entry, args.limit, cfg=command == 'cfg') for entry in entries]
    report = dict(format='happywars-selfservice-native-1', command=command, image=str(image.path),
                  image_sha256=image.sha256, image_base=image.base, instruction_budget=args.limit,
                  options=dict(jump_tables=args.jump_tables, call_depth=args.follow_calls), traces=traces,
                  launcher_sha256=sha256(Path(__file__).read_bytes()).hexdigest(),
                  resolver_sha256=sha256(Path(resolver.__file__).read_bytes()).hexdigest(),
                  limitations=['Static candidate paths are not a recovered C++ function or gameplay proof.',
                               'Unknown values and transfers remain unresolved. Calls are not entered by default.',
                               'Bounded table/call analysis does not prove runtime initialization or all callers.'])
    if enhanced:
        report['engine_sha256'] = sha256(Path(engine.__file__).read_bytes()).hexdigest()
    target = work / 'output' / (args.label + '.json')
    target.write_text(json.dumps(report, indent=2) + '\n', 'utf-8')
    target.with_suffix('.asm').write_text(resolver.render(report), 'utf-8')
    for row in traces:
        print(f"{row['entry_rva']:#x}: {row['instruction_count']} instructions")
    print(f'Saved {target}')
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('command', choices=['inspect', 'cfg', 'trace', 'corpus', 'preserve'])
    parser.add_argument('--work-dir', type=Path, required=True,
                        help='Task directory below this project/work; reports go in its output child')
    args, remaining = parser.parse_known_args()
    work = args.work_dir.resolve()
    workspace_work = (ROOT / 'work').resolve()
    if not work.is_relative_to(workspace_work) or work == workspace_work:
        parser.error('--work-dir must be a task directory below this project/work')
    (work / 'output').mkdir(parents=True, exist_ok=True)
    if args.command in ('cfg', 'trace'):
        return trace(args.command, work, remaining)
    if args.command == 'inspect':
        explorer = native_explorer()
        explorer.HERE = work
        sys.argv = [str(Path(__file__)), *remaining]
        explorer.main()
        return 0
    if remaining:
        parser.error(f'{args.command} accepts no additional options')
    if args.command == 'corpus':
        inventory = load_script('work/codex/path_mover_recovery_20261109/corpus.py', '_hw_shared_inventory')
        inventory.HERE = work
        inventory.main()
        return 0
    verifier = load_script('tests/verify_bfbr_corpus.py', '_hw_shared_preservation')
    verifier.REPORT = work / 'output/preserved_corpus.json'
    return verifier.main()


if __name__ == '__main__':
    raise SystemExit(main())
