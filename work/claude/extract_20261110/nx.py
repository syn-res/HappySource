"""Claude's bounded original-x86 harness (Unicorn). Reuses Codex's Machine class by import only (its main() is
never called); nothing is written outside this directory. No client, OS or DLL code runs."""
import importlib.util, sys, json, struct
from pathlib import Path
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.dont_write_bytecode = True
def _load(rel, name):
    p = ROOT / rel
    sys.path.insert(0, str(p.parent))
    spec = importlib.util.spec_from_file_location(name, p)
    m = importlib.util.module_from_spec(spec); sys.modules[name] = m; spec.loader.exec_module(m); return m
fixture = _load('work/codex/hud_recovery/native_checks.py', '_claude_fixture')
recover = sys.modules['recover']
def machine():
    image = recover.resolver.Image()
    return fixture.Machine(image), image
WHOLE = [(0, 0x4000000)]   # used only for leaf routines; any call must still be stubbed or it is reported
def cstr(m, addr, text):
    m.uc.mem_write(addr, text.encode('ascii') + b'\0'); return addr
def save(name, cases, image):
    out = HERE / 'output' / (name + '.json')
    out.write_text(json.dumps({'image_sha256': image.sha256, 'cases': cases, 'passed': len(cases)}, indent=1) + '\n', 'utf-8')
    print(f'{name}: {len(cases)} cases passed -> {out}')
