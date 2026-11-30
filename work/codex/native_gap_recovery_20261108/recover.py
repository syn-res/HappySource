"""Read-only PC 1.70 native explorer; all new outputs stay in this directory."""
from pathlib import Path
import importlib.util

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
spec = importlib.util.spec_from_file_location('_gap_native_explorer', ROOT / 'work/codex/hud_recovery/recover.py')
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
tool.HERE = HERE
resolver = tool.resolver
cstring = tool.cstring

if __name__ == '__main__':
    tool.main()
