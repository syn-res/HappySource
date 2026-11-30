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

ROOT = Path(r"C:\Users\Perfectsyn\Downloads\Happy Wars")
EXE = ROOT / "build/claude-script/Release/hwrt.exe"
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
    # GimmickModelParam prototypes_ FieldMonument buildPoint_ 1000 (buildTime_ 1) at warrior ConstructSpeed 100.
    assert 9.8 < held < 10.4, out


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


HIT = re.compile(r"hit: (\S+) (\S+) (\S+) -> (\S+) ([\d.]+) damage \((front|back)(, guarded)?\), hp ([\d.]+)/(\d+)")


def test_attack_combo_defeats_opponent():
    # Left-click chain attack1..attack6 (H_attack_07/08 do not exist) against a standing Black warrior.
    # Warrior Lvl1 vs Lvl1: PlayerDamageParam DamagePower(100, 100) = 9.297 x damageRate_ (H_attack_01 1.0, _02 0.7, ...).
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "250", "--passive-opponents",
                   "--test-attack", "30")
    hits = HIT.findall(out)
    assert hits and "was defeated by Player" in out, out
    rates = {"attack1": 1.0, "attack2": 0.7, "attack3": 0.8, "attack4": 1.0, "attack5": 0.8, "attack6": 1.1}
    for who, action, hit, target, dmg, side, guarded, hp, hpmax in hits:
        assert who == "Player" and side == "front" and not guarded and hpmax == "80", out
        assert hit == "H_attack_0" + action[-1] and abs(float(dmg) - 9.297 * rates[action]) < 0.02, (action, dmg)
    assert [h[1] for h in hits[:6]] == list(rates), [h[1] for h in hits]  # one full chain before restarting
    back = float(re.search(r"opponent back after ([\d.]+)s", out).group(1))
    assert 7.5 < back < 8.5 and re.search(r"\S+ respawned at gcmo", out), out  # RebirthTimer 8 s, own castle
    cues = int(re.search(r"(\d+) sound cues requested", out).group(1))
    assert cues >= 14, cues  # BGM10001 + a PlayGameAttackSe per swing + die sounds (action script events)


def test_guard_reduces_frontal_damage():
    # The bot attacks the player; a held guard (Space, HitState GUARD) scales a front hit by
    # GuardDamageCoef(GuardLvl 100, 9.30) = 0.310 -> 2.88; unguarded attack1 hits do 9.30.
    guard, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "250", "--test-guard", "6")
    idle, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "250", "--test-idle", "6")
    g = [h for h in HIT.findall(guard) if h[3] == "Player"]
    i = [h for h in HIT.findall(idle) if h[3] == "Player"]
    assert g and all(h[6] for h in g), guard
    assert any(h[1] == "attack1" and abs(float(h[4]) - 2.88) < 0.03 for h in g), g
    assert i and not any(h[6] for h in i) and any(h[1] == "attack1" and abs(float(h[4]) - 9.297) < 0.02 for h in i), i
    hp = lambda out: float(re.search(r"test-defend: player hp [\d.]+ -> ([\d.]+)", out).group(1))
    assert hp(guard) > hp(idle) + 15, (hp(guard), hp(idle))


def test_back_attacks_defeat_player_then_respawn_menu():
    # From behind, damage doubles (PlayerBasicParam backAttackCoef_ 2); 80 HP falls and the respawn menu appears.
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "-250", "--test-idle", "20",
                   size="640x360")
    hits = [h for h in HIT.findall(out) if h[3] == "Player"]
    assert hits and all(h[5] == "back" for h in hits), out
    assert any(h[1] == "attack1" and abs(float(h[4]) - 18.594) < 0.03 for h in hits), hits
    assert "Player was defeated by" in out and re.search(r"Player \(White\) (dying|dead) hp 0\.0", out), out
    yellow = sum(1 for r_, g, b in px if r_ > 200 and g > 160 and b < 110)  # respawn menu highlight
    assert yellow > 30, yellow


def test_castle_monument_falls_to_victory():
    # Castle durability = prototypes_ CastleMonument buildPoint_ 2700; a hit does GimmickAttackLvl x gimmickDamageRate_
    # x CastleDamageRate (warrior Lvl5: 200 x 1.1 = 220 for H_attack_01). Destroying it ends the match.
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--level", "5", "--test-siege", "castle",
                   size="640x360")
    first = re.search(r"gimmick hit: Player H_attack_01 -> castle gcmoA_001 ([\d.]+) damage, hp (\d+)/2700", out)
    assert first and abs(float(first.group(1)) - 220) < 0.1, out
    assert "game set: White wins" in out and "test-siege: castle fell" in out, out
    yellow = sum(1 for r_, g, b in px if r_ > 200 and g > 160 and b < 110)  # VICTORY banner
    assert yellow > 30, yellow


def test_enemy_gate_breaks():
    # Gate: prototypes_ CastleGate hp_ 15000, resistPhysics_ 0.4 (Lvl5 H_attack_01: 200 x 1.0 x 0.4 = 80 per hit).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--level", "5", "--test-siege", "gate")
    first = re.search(r"gimmick hit: Player H_attack_01 -> Black gate ([\d.]+) damage, hp (\d+)/15000", out)
    assert first and abs(float(first.group(1)) - 80) < 0.1, out
    assert "Black gate broken by Player" in out and "test-siege: gate fell" in out, out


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

