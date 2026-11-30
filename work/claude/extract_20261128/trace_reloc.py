"""CFG / trace through Codex's resolver v2 with one extra, explicitly labelled hypothesis: `.reloc` holds code.

Why: the protector routes real functions into the `.reloc` section (characteristics 0x40000040, not executable).
Example: command::RemoteRepeat 294BF0 -> 294F30 -> jmp 0x246853E, whose bytes decode as an ordinary MSVC prologue
(`mov [esp-4],ebp; lea esp,[esp-4]; push esp; pop ebp; push -1; push SEH`). Codex's native run of the unpacked
client faulted with an execute access violation at RVA 0x0247EE94 (also `.reloc`; work/codex/unpacked_executor/
RESULTS.md). The stock resolver treats `.reloc` as data and stops with `invalid_or_external_target_set`.

This driver subclasses Codex's Image (Codex's files are imported, never edited) so that `.reloc` counts as code. It
is used only to follow transfers that the original code makes into `.reloc`; every instruction decoded there is
listed in the report under `reloc_instructions` so the hypothesis stays visible. Everything else (jump tables,
bounded call following, unresolved transfers) is the unchanged v2 engine.

Usage:
  python -B trace_reloc.py --entry 0x294F30 --label rr_accept [--limit N] [--follow-calls D] [--no-tables]
"""
import argparse, json, sys
from hashlib import sha256
from pathlib import Path

import img

HERE = Path(__file__).resolve().parent
resolver = img.resolver
advanced = img._load('work/codex/stub_resolver/advanced.py', 'advanced')

RELOC_FLAG = 'reloc-as-code hypothesis'


class RelocImage(resolver.Image):
    def __init__(self):
        super().__init__()
        self.reloc = next(s for s in self.sections if s.Name.rstrip(b'\0') == b'.reloc')

    def in_reloc(self, rva):
        s = self.reloc
        return s.VirtualAddress <= rva < s.VirtualAddress + s.SizeOfRawData

    def executable(self, rva):
        return super().executable(rva) or self.in_reloc(rva)


def run(entries, label, limit=4000, depth=2, tables=True, cfg=True):
    image = RelocImage()
    traces = [advanced.walk(image, image.rva(e), limit, cfg=cfg, call_depth=depth, jump_tables=tables) for e in entries]
    reloc = sorted({int(i['rva']) for t in traces for i in t.get('instructions', []) if image.in_reloc(int(i['rva']))})
    report = dict(format='happywars-selfservice-native-1', command='cfg' if cfg else 'trace', image=str(image.path),
                  image_sha256=image.sha256, image_base=image.base, instruction_budget=limit,
                  options=dict(jump_tables=tables, call_depth=depth, reloc_as_code=True), traces=traces,
                  hypothesis=RELOC_FLAG, reloc_instructions=[f'{r:08X}' for r in reloc],
                  driver_sha256=sha256(Path(__file__).read_bytes()).hexdigest(),
                  resolver_sha256=sha256(Path(resolver.__file__).read_bytes()).hexdigest(),
                  engine_sha256=sha256(Path(advanced.__file__).read_bytes()).hexdigest(),
                  limitations=['Static candidate paths are not a recovered C++ function or gameplay proof.',
                               '.reloc bytes are decoded as code only where traced control flow enters them.',
                               'Unknown values and transfers remain unresolved.'])
    out = HERE / 'output' / (label + '.json')
    out.write_text(json.dumps(report, indent=1) + '\n', 'utf-8')
    out.with_suffix('.asm').write_text(resolver.render(report), 'utf-8')
    for t in traces:
        print(f"{t['entry_rva']:#x}: {t['instruction_count']} instructions, {len(reloc)} in .reloc, stops {len(t.get('stops', []))}")
    print('Saved', out)
    return report


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('--entry', action='append', required=True, type=lambda v: int(v, 0))
    p.add_argument('--label', required=True)
    p.add_argument('--limit', type=int, default=4000)
    p.add_argument('--follow-calls', type=int, default=2)
    p.add_argument('--no-tables', action='store_true')
    a = p.parse_args()
    run(a.entry, a.label, a.limit, a.follow_calls, not a.no_tables)
