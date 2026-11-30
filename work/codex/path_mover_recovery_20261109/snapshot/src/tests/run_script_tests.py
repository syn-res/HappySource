"""Regression checks for the Squirrel 2.1.1 script host (src/runtime/script.*).

The original scripts are run unmodified from the encrypted Data/. Expected values are taken independently from
the decoded source text (CP932) rather than from the runtime.
Usage: python src/tests/run_script_tests.py   (HWRT_EXE overrides build/runtime/Release/hwrt.exe)
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = Path(os.environ.get("HWRT_EXE", ROOT / "build/runtime/Release/hwrt.exe"))
DATA = ROOT / "Data"
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "work/claude"))


def run(*args):
    return subprocess.run([str(EXE), *map(str, args)], capture_output=True, text=True, timeout=1800)


def stage_setting_source(stage):
    import bres  # work/claude/bres.py (independent Python reader)
    from bfbr_decode import decode_bfbr
    raw = (DATA / "stage/mini" / f"{stage}.bres").read_bytes()
    for name, _, size, _, payload in bres.files(bres.parse(decode_bfbr(raw, recover_adler=True))):
        if name and name.lower() == "stage_setting.nut":
            return payload[:size].decode("cp932")
    raise RuntimeError("stage_setting.nut not found via work/claude/bres.py")


def expected_case(text, setting):
    """SetGimmickColor/Build calls of GimmickSetting `case N:` (uncommented lines), plus the file list."""
    body = text[text.index("function GimmickSetting"):]
    start = body.index(f"case {setting}:")
    end = body.index("break;", start)
    block = "\n".join(l for l in body[start:end].splitlines() if not l.strip().startswith("//"))
    colours = {t: {"BLACK": 0, "WHITE": 1, "UNKNOWN": 2}[c]
               for t, c in re.findall(r'SetGimmickColor\(\s*"([^"]+)"\s*,\s*POWER_COLOR_(\w+)', block)}
    builds = {t: {"COMPLETE": 0, "MATERIALS": 1, "BROKEN": 2}[c]
              for t, c in re.findall(r'SetGimmickBuild\(\s*"([^"]+)"\s*,\s*RULE_BUILDING_STATE_(\w+)', block)}
    lst = text[text.index("gStageGimmickFileList"):]
    lst = lst[:lst.index("]")]
    files = re.findall(r'^\s*"(\w+)\.bres"', lst, re.M)
    return colours, builds, files


def parse_output(stdout):
    colours = {t: int(c) for t, c in re.findall(r"^color (\S+) (\d+)$", stdout, re.M)}
    builds = {t: int(c) for t, c in re.findall(r"^build (\S+) (\d+)$", stdout, re.M)}
    files = re.findall(r"^file (\S+)$", stdout, re.M)
    return colours, builds, files


def test_all_original_scripts_compile():
    r = run("--script-check", DATA)
    m = re.search(r"scripts: (\d+) compiled \((\d+) embedded in \.bres, (\d+) bytes\), (\d+) failures", r.stdout)
    assert m, r.stdout[-2000:] + r.stderr
    files, embedded, _, failures = map(int, m.groups())
    assert failures == 0 and r.returncode == 0, r.stdout[-4000:]
    # 128 loose Data/**/*.nut + 104 embedded (56 stage_setting.nut, 48 campaign CM:missionNN.nut) = 232, the same
    # total as Codex's independent script inventory (work/claude/script_calls.json "scripts": 232).
    assert (files, embedded) == (232, 104), m.group(0)


def test_cp932_trail_backslash_is_literal():
    # 表 is CP932 95 5C; its trail byte is '\'. The stock lexer would read "\x95\\..." as an escape
    # (cam_TUTORIAL_01 line 1175 failed with "unrecognised escaper char"). The value must keep the exact bytes.
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp) / "sjis.nut"
        p.write_bytes(b'print("\x95\x5c\x8e\xa6\\n"); print(@"\x95\x5c"); // \x95\x5c\n')
        r = subprocess.run([str(EXE), "--script-run", str(p)], capture_output=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.replace(b"\r\n", b"\n").startswith(b"\x95\x5c\x8e\xa6\n\x95\x5c"), r.stdout  # CRT text mode


def check_stage_setting(stage, setting):
    r = run(DATA / "stage/mini" / f"{stage}.bres", "--stage-setting", "--setting", setting)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "errors=0" in r.stdout and "ran=1" in r.stdout, r.stdout
    got = parse_output(r.stdout)
    want = expected_case(stage_setting_source(stage), setting)
    assert got == want, (got, want)
    return got


def test_sligB_stage_setting_case0():
    colours, builds, files = check_stage_setting("sligB", 0)
    assert colours["gcmoA_001"] == 0 and colours["gcmoB_001"] == 1 and colours["gfmo_001"] == 2
    assert len(builds) == 14 and set(builds.values()) == {0}
    assert files[0] == "gall01" and "gshe02" not in files  # commented-out entries are excluded by the compiler


def test_sligB_stage_setting_case2():
    _, builds, _ = check_stage_setting("sligB", 2)
    assert sorted(builds) == ["Bgbal01_002", "Bgbal01_005", "Wgbal01_002", "Wgbal01_005"]


def test_unimplemented_native_is_an_error():
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp) / "probe.nut"
        p.write_bytes(b'SetGimmickColor("x", POWER_COLOR_WHITE);\nscr_BotPlayerSpawnToWorld(0);\n')
        r = run("--script-run", p)
    assert r.returncode != 0, r.stdout + r.stderr
    assert "color x 1" in r.stdout, r.stdout
    assert "the index 'scr_BotPlayerSpawnToWorld' does not exist" in r.stderr, r.stderr


FOREST = DATA / "campaign/default/cam_WARS_Forest.bres"


def test_versus_mission_white_wins():
    r = run("--mission", FOREST, "--mission-seconds", 8, "--mission-winner", "white")
    assert r.returncode == 0 and not r.stderr, r.stdout + r.stderr
    out = r.stdout
    # scr_SetRebirthTime( SCR_REBIRTH_TARGET_BLACK, SCR_REBIRTH_TYPE_SPECIAL, 26 ) with the RECOVERED native values
    # (TARGET_BLACK 2, TYPE_SPECIAL 2: docs/EXECUTABLE_RECOVERY.md; the earlier inferred TYPE_SPECIAL was 5).
    assert "mission: rebirth target=2 type=2 seconds=26" in out, out
    assert "script> [sample mission] start()" in out, out
    # scr_WaitStart(1.0), then mis_WaitGameStart polls once per 1/30 s frame until PLAYING at t=5 s
    polls = out.count("mis_WaitGameStart state = 3")
    assert 115 <= polls <= 125, polls
    assert "mission: t=8.03 running=0 callbacks=2" in out, out
    assert "mission: result clear" in out and "close condition text 0" in out and "callbacks=0 result=clear" in out, out
    assert "script> Game Set Win White!" in out, out


def test_versus_mission_black_wins():
    r = run("--mission", FOREST, "--mission-seconds", 8, "--mission-winner", "black")
    assert r.returncode == 0 and not r.stderr, r.stdout + r.stderr
    assert "callbacks=0 result=failure" in r.stdout and "Game Set Win BLACK!" in r.stdout, r.stdout


def test_arena_mission_judges_kills_on_time_over():
    # cam_WARS_Colosseum: bots told not to march on / damage castles; on MESSAGE_GAME_TIME_OVER the mission judges
    # team kills (test host: player White, kills 3 : 1) and reports success.
    r = run("--mission", DATA / "campaign/default/cam_WARS_Colosseum.bres", "--mission-seconds", 7,
            "--mission-post", "MESSAGE_GAME_TIME_OVER")
    assert r.returncode == 0 and not r.stderr, r.stdout + r.stderr
    out = r.stdout
    assert out.count("march castle monument 0") == 4 and out.count("damage castle monument 0") == 4, out
    assert "[arena mission] kills 3 : 1" in out and "callbacks=0 result=success running=0" in out, out


def test_recovered_constants_take_precedence():
    table = (ROOT / "src/runtime/script_consts.inc").read_text(encoding="utf-8")
    assert '{"MESSAGE_GAME_SET_WIN_WHITE", 12},  // RECOVERED' in table  # inferred order had given 2
    assert '{"MESSAGE_GAME_SET_WIN_BLACK", 11},  // RECOVERED' in table
    assert table.count("// RECOVERED") == 545 and "// INFERRED" in table


def test_native_constant_table_is_reproducible():
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "consts.inc"
        subprocess.run([sys.executable, str(ROOT / "src/tools/gen_script_consts.py"), str(ROOT / "HappyWars.exe"), str(out)],
                       check=True, capture_output=True)
        assert out.read_bytes() == (ROOT / "src/runtime/script_consts.inc").read_bytes()
    table = (ROOT / "src/runtime/script_consts.inc").read_text(encoding="utf-8")
    order = [n for n in re.findall(r'"(GAME_STATE_\w+)", (\d+)', table)]
    assert [n for n, _ in sorted(order, key=lambda x: int(x[1]))] == [
        "GAME_STATE_NO_EXIST", "GAME_STATE_SYNC_START", "GAME_STATE_START_ENTRY", "GAME_STATE_START_COUNT_DOWN",
        "GAME_STATE_PLAYING", "GAME_STATE_SUDDEN_DEATH", "GAME_STATE_SET", "GAME_STATE_RESULT", "GAME_STATE_ENDING",
        "GAME_STATE_ENDED"]


def main():
    tests = [(n, f) for n, f in globals().items() if n.startswith("test_") and callable(f)]
    failed = 0
    for name, fn in tests:
        try:
            fn()
            print("PASS", name)
        except Exception as e:  # noqa: BLE001
            failed += 1
            print("FAIL", name, "-", str(e)[:3000])
    print(f"{len(tests) - failed}/{len(tests)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
