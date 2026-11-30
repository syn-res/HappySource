"""Read-only access to the canonical PC 1.70 analysis image through Codex's resolver (imported, never edited).

Usage:
  python -B img.py vtable RVA [COUNT]      dword slots of a vtable, with whether each target is executable
  python -B img.py dis RVA [COUNT]         linear disassembly (address-preserving; protector jumps shown as-is)
  python -B img.py str RVA                 the zero-terminated ASCII / UTF-16 string at RVA
  python -B img.py xref VALUE              every 4-byte occurrence of VALUE (as an absolute VA) in the raw image
"""
import importlib.util, struct, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.dont_write_bytecode = True


def _load(rel, name):
    p = ROOT / rel
    sys.path.insert(0, str(p.parent))
    spec = importlib.util.spec_from_file_location(name, p)
    m = importlib.util.module_from_spec(spec)
    sys.modules[name] = m
    spec.loader.exec_module(m)
    return m


resolver = _load('work/codex/stub_resolver/resolver.py', '_claude_resolver')
_image = None


def image():
    global _image
    if _image is None:
        _image = resolver.Image()
    return _image


def dword(rva):
    return struct.unpack('<I', image().read(rva, 4))[0]


def to_rva(value):
    im = image()
    return value - im.base if value >= im.base else value


def vtable(rva, count=24):
    im = image()
    rows = []
    for i in range(count):
        value = dword(rva + 4 * i)
        target = to_rva(value)
        try:
            ex = im.executable(target)
        except Exception:
            ex = False
        rows.append((i, rva + 4 * i, value, target, ex))
    return rows


def dis(rva, count=40):
    im = image()
    out = []
    at = rva
    for _ in range(count):
        ins = im.instruction(at)
        if ins is None:
            out.append((at, '??', ''))
            break
        out.append((at, ins.mnemonic, ins.op_str))
        at += ins.size
    return out


def cstring(rva, limit=200):
    raw = image().read(rva, limit)
    if len(raw) > 1 and raw[1] == 0 and raw[0] != 0:
        text = raw.decode('utf-16-le', 'replace').split('\0')[0]
    else:
        text = raw.split(b'\0')[0].decode('latin-1')
    return text


def xref(value):
    im = image()
    needle = struct.pack('<I', value)
    hits = []
    start = 0
    data = im.data
    while True:
        at = data.find(needle, start)
        if at < 0:
            break
        hits.append(at)
        start = at + 1
    # file offsets -> RVAs
    rvas = []
    for off in hits:
        for s in im.sections:
            if s.PointerToRawData <= off < s.PointerToRawData + s.SizeOfRawData:
                rvas.append(s.VirtualAddress + off - s.PointerToRawData)
    return rvas


if __name__ == '__main__':
    cmd = sys.argv[1]
    arg = int(sys.argv[2], 0)
    if cmd == 'vtable':
        for i, at, value, target, ex in vtable(to_rva(arg), int(sys.argv[3], 0) if len(sys.argv) > 3 else 24):
            print(f'[{i:2}] {at:08X}: {value:08X} -> rva {target:08X} {"code" if ex else "-"}')
    elif cmd == 'dis':
        for at, m, o in dis(to_rva(arg), int(sys.argv[3], 0) if len(sys.argv) > 3 else 40):
            print(f'{at:08X}  {m} {o}')
    elif cmd == 'str':
        print(repr(cstring(to_rva(arg))))
    elif cmd == 'xref':
        for r in xref(arg):
            print(f'{r:08X}')
