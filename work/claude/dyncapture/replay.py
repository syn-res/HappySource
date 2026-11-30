"""replay.py - replay a hwcapture.py hit in Unicorn with the recorded state instead of guessed initialization.

Maps the given PE at the CAPTURED module base (applying its relocations, so pointers in captured memory agree), writes
every memory dump recorded for that hit at its recorded address, restores the recorded registers and runs from the
recorded EIP. Every indirect call / jump / ret target taken is logged, so a computed transfer that static tools could
not resolve is reported with its actual destination. Execution stops at the first access to memory that was not
captured (reported as the next value to capture), at a stop RVA, or at the instruction budget.

usage: python replay.py CAPTURE_DIR LABEL N IMAGE_PE [--stop RVA] [--budget N] [--map extra.bin@0xADDR ...]
For the game, IMAGE_PE is the decoded analysis image (work/codex/unpack/HappyWars.analysis.pe); its section layout
matches the running client, and it is relocated here from 0x10000000 to the captured base.
"""
import json, os, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(HERE, '../../codex/unpack/deps'), os.path.join(HERE, '../../codex/unpack/static/deps')]
import pefile, capstone
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED, UC_PROT_ALL
from unicorn import x86_const as ux


def load_event(cap, label, n):
    for line in open(os.path.join(cap, 'capture.jsonl'), encoding='utf-8'):
        e = json.loads(line)
        if e.get('kind') == 'hit' and e['label'] == label and e['n'] == n:
            return e
    raise SystemExit(f'no hit {label} #{n}')


def base_of(cap):
    for line in open(os.path.join(cap, 'capture.jsonl'), encoding='utf-8'):
        e = json.loads(line)
        if e.get('kind') == 'process':
            return int(e['base'], 16)


def main(argv):
    cap, label, n, image = argv[0], argv[1], int(argv[2]), argv[3]
    stops, budget, extra = set(), 20000, []
    i = 4
    while i < len(argv):
        if argv[i] == '--stop': stops.add(int(argv[i + 1], 16)); i += 2
        elif argv[i] == '--budget': budget = int(argv[i + 1]); i += 2
        elif argv[i] == '--map': extra.append(argv[i + 1]); i += 2
        else: raise SystemExit(argv[i])
    ev, base = load_event(cap, label, n), base_of(cap)
    pe = pefile.PE(image)
    pe.relocate_image(base)
    size = (pe.OPTIONAL_HEADER.SizeOfImage + 0xFFF) & ~0xFFF
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(base, size)
    uc.mem_write(base, pe.get_memory_mapped_image()[:size])
    mapped = []
    def map_bytes(addr, data):
        lo, hi = addr & ~0xFFF, (addr + len(data) + 0xFFF) & ~0xFFF
        for page in range(lo, hi, 0x1000):
            if not any(a <= page < b for a, b in mapped) and not base <= page < base + size:
                uc.mem_map(page, 0x1000, UC_PROT_ALL); mapped.append((page, page + 0x1000))
        uc.mem_write(addr, data)
    for d in ev.get('dumps', []):
        map_bytes(int(d['addr'], 16), open(os.path.join(cap, d['file']), 'rb').read())
    for spec in extra:
        f, a = spec.split('@'); map_bytes(int(a, 16), open(f, 'rb').read())
    regs = {k: int(v, 16) for k, v in ev['regs'].items()}
    for r in ('eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp', 'esp', 'eip'):
        uc.reg_write(getattr(ux, 'UC_X86_REG_' + r.upper()), regs[r])
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    trace, transfers, state = [], [], {'last': None, 'count': 0, 'stop': None}

    def hook(u, addr, sz, _):
        state['count'] += 1
        prev = state['last']
        if prev and prev[1] in ('ret', 'jmp', 'call') and prev[2].find('0x') != 0 and addr != prev[0] + prev[3]:
            transfers.append(dict(at=hex(prev[0] - base), insn=f"{prev[1]} {prev[2]}", to=hex(addr - base)))
        ins = next(md.disasm(bytes(u.mem_read(addr, 16)), addr), None)
        state['last'] = (addr, ins.mnemonic, ins.op_str, ins.size) if ins else None
        if len(trace) < 400:
            trace.append(f"{addr - base:07x} {ins.mnemonic} {ins.op_str}" if ins else f"{addr - base:07x} ?")
        if (addr - base) in stops:
            state['stop'] = 'stop rva'; u.emu_stop()

    def unmapped(u, access, addr, sz, value, _):
        state['stop'] = f'needs memory at {addr:#x} ({sz} bytes, access {access})'
        return False
    uc.hook_add(UC_HOOK_CODE, hook)
    uc.hook_add(UC_HOOK_MEM_UNMAPPED, unmapped)
    try:
        uc.emu_start(regs['eip'], 0, count=budget)
    except Exception as e:
        state['stop'] = state['stop'] or str(e)
    result = dict(label=label, n=n, base=hex(base), start=hex(regs['eip'] - base), instructions=state['count'],
                  stop=state['stop'] or 'budget', eax=hex(uc.reg_read(ux.UC_X86_REG_EAX)), transfers=transfers,
                  trace_head=trace[:60])
    out = os.path.join(cap, f'replay_{label}_{n}.json')
    json.dump(result, open(out, 'w'), indent=1)
    print(json.dumps({k: result[k] for k in ('start', 'instructions', 'stop', 'eax')}), '\ntransfers:',
          result['transfers'][:12], '\n->', out)


if __name__ == '__main__':
    main(sys.argv[1:])
