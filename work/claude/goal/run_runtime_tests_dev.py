"""Run src/tests/run_runtime_tests.py against build/claude-dev instead of build/runtime."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "src/tests"))
import run_runtime_tests as suite  # noqa: E402

suite.EXE = ROOT / "build/claude-dev/Release/hwrt.exe"
sys.exit(suite.main())
