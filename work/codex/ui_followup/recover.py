"""Requests 1-5: reuse hash-gated read-only native tools with separate outputs."""
from pathlib import Path
import importlib.util
import sys

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
sys.path.insert(0,str(ROOT/'work/codex/hud_recovery'))
_spec=importlib.util.spec_from_file_location('_hud_native_evidence',ROOT/'work/codex/hud_recovery/recover.py')
_tool=importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_tool)
_tool.HERE=HERE
resolver=_tool.resolver
cstring=_tool.cstring

if __name__=='__main__':_tool.main()
