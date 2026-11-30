# HappySource

Source-built, editable rebuild of the Happy Wars PC 1.70 client (`hwrt`), with its tests, tools and the research
scripts behind it. Private record of the work.

This repository holds no original game files. `Data/`, the client and launcher, the Steam libraries and the unpacked
executable stay outside version control (see `.gitignore`). The rebuild needs a local copy of the original `Data/`
folder to run.

## Layout
- `src/runtime`: the hwrt runtime (C++20, Direct3D 11 / Direct2D / XAudio2); `src/vendor`: Squirrel 2.1.1.
- `src/tests`: runtime test suite (`run_runtime_tests.py`), class matrix.
- `src/tools`: asset pipeline (export / import / overlay of the game's archives).
- `tools/`, `tests/`, `bfbr_decode.py`: recovery launcher, archive decoder and its tests.
- `work/claude`, `work/codex`: research scripts (no binaries, captures or notes).

## Build
```powershell
cmake -S src -B build/claude-dev -G "Visual Studio 18 2026" -A x64
cmake --build build/claude-dev --config Release --target hwrt
```

## Run
```powershell
.\build\claude-dev\Release\hwrt.exe --ui flow --profile clone
```
