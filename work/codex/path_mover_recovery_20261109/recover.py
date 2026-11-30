"""Read-only native explorer, with outputs isolated for the three HUD gaps."""
from pathlib import Path
import importlib.util

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
spec = importlib.util.spec_from_file_location('_hud_gap_explorer', ROOT/'work/codex/hud_recovery/recover.py')
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
tool.HERE = HERE
resolver = tool.resolver
cstring = tool.cstring

if __name__ == '__main__':
    tool.main()
