"""Regression checks for the hwrt runtime. Requires build/runtime (and Codex's audit for the BFBR test).

The runtime reads the original encrypted Data/ directly; no prepared assets are needed.
Usage: python src/tests/run_runtime_tests.py
"""
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "build/runtime/Release/hwrt.exe"
DATA = ROOT / "Data"
AUDIT = ROOT / "work/codex/planning/bfbr_audit.json"
CLEAR = (92, 140, 199)  # 0.36, 0.55, 0.78 clear colour


def run(*args):
    return subprocess.run([str(EXE), *map(str, args)], capture_output=True, text=True, timeout=900)


def shot(*args, size="320x240"):
    from PIL import Image
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "shot.bmp"
        r = run(*args, "--size", size, "--screenshot", out)
        assert r.returncode == 0, r.stdout + r.stderr
        im = Image.open(out).convert("RGB")
        im.load()
    raw = im.tobytes()
    return r.stdout, [tuple(raw[i:i + 3]) for i in range(0, len(raw), 3)]


def covered(pixels):
    return [p for p in pixels if max(abs(a - b) for a, b in zip(p, CLEAR)) > 8]


def test_corpus_parses_from_data():
    r = run("--check", DATA)
    m = re.search(r"bres=(\d+) models=(\d+) triangles=(\d+) textures=(\d+) collision=(\d+)/(\d+) "
                  r"navmesh=(\d+)/(\d+) failures=(\d+)", r.stdout)
    assert r.returncode == 0 and m, r.stdout + r.stderr
    assert tuple(map(int, m.groups())) == (539, 2842, 14076692, 10076, 288, 4059463, 56, 204812, 0), m.group(0)


def test_bfbr_decoder_matches_audit():
    audit = {f["path"]: f for f in json.loads(AUDIT.read_text(encoding="utf-8"))["files"]}
    r = run("--bfbr-hashes", DATA)
    assert r.returncode == 0, r.stderr
    got = {}
    for line in r.stdout.splitlines():
        path, digest, recovered = line.split()
        got["Data/" + path] = (digest, recovered == "1")
    assert set(got) == set(audit), "file sets differ"
    for path, f in audit.items():
        assert got[path][0] == f["decoded_sha256"], path
        assert got[path][1] == (f["decode_status"] != "strict"), path


def test_bfbr_rejects_tampering():
    src = DATA / "json/gimmick/GimmickModelParam.json"
    with tempfile.TemporaryDirectory() as tmp:
        bad = Path(tmp) / "bad.json"
        data = bytearray(src.read_bytes())
        data[40] ^= 1  # flips one ciphertext bit
        bad.write_bytes(bytes(data))
        shutil.copy(src, Path(tmp) / "good.json")
        r = run("--bfbr-hashes", tmp)
    assert r.returncode == 1 and "bad.json" in r.stderr and "good.json" in r.stdout, r.stdout + r.stderr


def test_render_textured_gimmick():
    out, px = shot(DATA / "gimmick/gcra01.bres")
    assert "gcra01.rrm: 60 vertices, 24 triangles" in out, out
    cov = covered(px)
    assert 0.05 < len(cov) / len(px) < 0.6
    assert sum(1 for r_, g, b in cov if r_ > 120 and g < 80 and b < 80) > 200  # red cracker texture


def test_skeletal_animation_changes_pose():
    base = (DATA / "character/mini/tbod.bres", "--yaw", "200", "--pitch", "10")
    out, bind = shot(*base)
    anim = ("--anim", DATA / "motion/tplayer.bres", "--clip", "Eng00BombSet.rra")
    out0, f0 = shot(*base, *anim, "--frame", "0")
    out50, f50 = shot(*base, *anim, "--frame", "50")
    assert "16/16 tracks bound" in out0, out0
    differs = lambda a, b: sum(1 for p, q in zip(a, b) if p != q)
    assert differs(bind, f0) > 2000 and differs(f0, f50) > 2000
    assert len(covered(f50)) > 1000


def test_loading_screen_localized():
    out, px = shot("--ui", "loading", "--lang", "jp", "--tip", "TXTIP00017", size="640x360")
    assert "language jp" in out and "79 tips" in out, out
    yellow = sum(1 for r_, g, b in px if r_ > 200 and g > 160 and b < 110)  # "Loading" label
    assert yellow > 60, yellow


def test_stage_scene():
    out, px = shot(DATA / "stage/mini/sligB.bres", "--stage", "--pitch", "28", "--zoom", "0.2")
    assert "added sligBstageobj.rrm: 97409 vertices" in out and "added 00_sky.rrm" in out, out
    assert len(set(px)) > 2000  # textured terrain, props and sky, not a flat clear


SLIGB = DATA / "stage/mini/sligB.bres"


def test_play_starts_in_castle_and_walks():
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--simulate", "2", "--navpath", "9000,3000")
    spawn = re.search(r"spawn \((-?\d+), (-?\d+), (-?\d+)\) at gcmoB_001", out)
    after = re.search(r"after 2.0s: \((-?\d+), (-?\d+), (-?\d+)\) (\w+)", out)
    path = re.search(r"navpath: (\d+) nodes", out)
    assert spawn and after and path, out
    sx, sy, sz = map(int, spawn.groups())
    # The tutorial's scr_PlayerSetForceRespawnPosition(16230, 100, -4022) inside the White castle.
    assert abs(sx - 16230) < 30 and sy == 100 and abs(sz + 4022) < 30, out
    ax, ay, az = map(int, after.groups()[:3])
    assert after.group(4) == "ground" and ((ax - sx) ** 2 + (az - sz) ** 2) ** 0.5 > 300, out
    assert int(path.group(1)) > 10 and len(set(px)) > 2000, out
    assert "respawn options: castle\n" in out, out  # all towers start neutral on sligB


def test_respawn_at_owned_tower_after_timer():
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--own-tower", "2", "--test-respawn", "1")
    m = re.search(r"respawned after ([\d.]+)s at \((-?\d+), (-?\d+), (-?\d+)\)", out)
    assert m and "respawn options: castle tower2" in out, out
    t, x, y, z = float(m.group(1)), *map(int, m.groups()[1:])
    assert 7.9 < t < 8.5, out  # RebirthTimer default 8 s
    assert abs(((x - 256) ** 2 + (z + 1417) ** 2) ** 0.5 - 400) < 5, out  # beside tower 2 (gfmo_002)


def test_tower_build_with_gimmick_key():
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--test-build", "1")
    assert "tower 1 is now White" in out and "respawn options: castle tower1" in out, out
    held = float(re.search(r"held gimmick ([\d.]+)s", out).group(1))
    assert 29.5 < held < 30.5, out  # placeholder build amount 3000 at ConstructSpeed 100


def test_start_barriers_and_stairs():
    # The gimmick_keep_out barriers block the stair tops until the match starts; then the stairs climb to y=700.
    def walk(countdown):
        out, _ = shot(SLIGB, "--play", "--countdown", countdown, "--walk-to", "16140,700,-5727")
        m = re.search(r"walk-to: reached (\d+)/(\d+) waypoints in ([\d.]+)s, at \((-?\d+), (-?\d+), (-?\d+)\)", out)
        assert m and "6 start barriers" in out, out
        return float(m.group(3)), int(m.group(5)), m.group(1) == m.group(2)
    t_open, y_open, done_open = walk("0")
    t_held, y_held, done_held = walk("60")
    assert done_open and y_open == 700 and t_open < 15, (t_open, y_open)
    assert done_held and t_held > 55, t_held  # held until the countdown removed the barriers


def test_stage_gimmicks_and_gate_opens():
    # All sligB placements with models are drawn; the White gate lifts for the White player who walks out.
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--yaw", "66.6", "--simulate", "7")
    assert "75 stage gimmicks drawn, 60 with collision, 14 built by the stage script, 2 gates, 0 untextured" in out, out
    m = re.search(r"after 7.0s: \((-?\d+), (-?\d+), (-?\d+)\) ground", out)
    assert m and int(m.group(1)) < 14000, out  # outside the White gate (ggat01_002 at x 14367)


def main():
    failures = 0
    for name, fn in [(k, v) for k, v in globals().items() if k.startswith("test_")]:
        try:
            fn()
            print(f"PASS {name}")
        except Exception as e:  # report all tests
            failures += 1
            print(f"FAIL {name}: {type(e).__name__}: {e}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
