"""Regression checks for the hwrt runtime. Requires build/runtime (and Codex's audit for the BFBR test).

The runtime reads the original encrypted Data/ directly; no prepared assets are needed.
Usage: python src/tests/run_runtime_tests.py   (HWRT_EXE overrides build/runtime/Release/hwrt.exe)
"""
import array
import json
import math
import os
import struct
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = Path(os.environ.get("HWRT_EXE", ROOT / "build/runtime/Release/hwrt.exe"))
DATA = ROOT / "Data"
AUDIT = ROOT / "work/codex/planning/bfbr_audit.json"
CLEAR = (92, 140, 199)  # 0.36, 0.55, 0.78 clear colour


def run(*args):
    return subprocess.run([str(EXE), *map(str, args)], capture_output=True, text=True, errors="replace", timeout=900)


def _damage_tables():
    """PlayerDamageParam grids decoded independently of the runtime (bfbr_decode.py), for expected values."""
    sys.path.insert(0, str(ROOT))
    from bfbr_decode import decode_bfbr, strict_json
    d = json.loads(strict_json(decode_bfbr((DATA / "json/player/PlayerDamageParam.json").read_bytes())))
    d = d["JsonPlayerParam"]["damageParam_"]["data"]

    def grid(row_key, col_key, value_key):
        rows = [d[f"{row_key}{i}"] for i in range(5)]
        cols = [d[f"{col_key}{i}"] for i in range(5)]
        v = [[d[f"{value_key}{i}{j}"] for j in range(5)] for i in range(5)]

        def at(row, col):
            def locate(axis, x):
                x = min(max(x, axis[0]), axis[4])
                i = 0
                while i < 3 and x > axis[i + 1]:
                    i += 1
                span = axis[i + 1] - axis[i]
                return i, (x - axis[i]) / span if span > 0 else 0
            r, tr = locate(rows, row)
            c, tc = locate(cols, col)
            a = v[r][c] + (v[r][c + 1] - v[r][c]) * tc
            b = v[r + 1][c] + (v[r + 1][c + 1] - v[r + 1][c]) * tc
            return a + (b - a) * tr
        return at

    return grid("DamageDefenseLvl_", "DamageAttackLvl_", "DamagePower_"), grid("GuardLvl_", "GuardBaseDamageLvl_",
                                                                               "GuardDamageCoef_")


_TABLES = None


def damage_power(attack, defense):
    """DamagePower(attack level, defence level), bilinear like CombatTables::Grid::At."""
    global _TABLES
    _TABLES = _TABLES or _damage_tables()
    return _TABLES[0](defense, attack)


def guard_coef(guard, base_damage):
    global _TABLES
    _TABLES = _TABLES or _damage_tables()
    return _TABLES[1](guard, base_damage)


# Starter equipment levels (ItemSetting initialEquipment_ -> ItemSeedParam): job Lvl1 levels + items. INFERRED sum.
# Warrior EquipmentSet01: Practice Sword attack +50, armour defense +70 / magic defense +70, Practice Shield guard +50.
WARRIOR_ATTACK, WARRIOR_DEFENSE, WARRIOR_GUARD = 100 + 50, 100 + 70, 100 + 50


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
    # RECOVERED placement 712BD0 (work/claude/extract_20261110/FINDINGS.md section 13): a point of the White castle's
    # StageSetTable area_ gcmoB_001 (rotated box, centre (16410.8, -4130.0), half sizes 983 x 1097).
    assert ((sx - 16410.8) ** 2 + (sz + 4130.0) ** 2) ** 0.5 < 1475 and sy < 100 + 700, out
    ax, ay, az = map(int, after.groups()[:3])
    assert after.group(4) == "ground" and ((ax - sx) ** 2 + (az - sz) ** 2) ** 0.5 > 300, out
    assert int(path.group(1)) > 10 and len(set(px)) > 2000, out
    assert "respawn options: castle\n" in out, out  # all towers start neutral on sligB


def test_respawn_at_owned_tower_after_timer():
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--own-tower", "2", "--test-respawn", "1")
    m = re.search(r"respawned after ([\d.]+)s at \((-?\d+), (-?\d+), (-?\d+)\)", out)
    assert m and "respawn options: castle tower2" in out, out
    t, x, y, z = float(m.group(1)), *map(int, m.groups()[1:])
    assert 6.9 < t < 7.5, out  # seedSetting_ SinglePlay NormalRebirthTime 7 s (Mode_Wars)
    # RECOVERED placement 712BD0 (work/claude/extract_20261110/FINDINGS.md section 13): a random point of the sligB
    # StageSetTable area_ gfmo_002 circle (centre (250.2, -1424.8), radius 425.2), between 100 and the radius from
    # the centre, on ground below the tower base + 200.
    d = ((x - 250.2) ** 2 + (z + 1424.8) ** 2) ** 0.5
    assert 99 <= d <= 426 and y < 250 + 200, (d, out[-800:])


def test_forced_respawn_position_is_used_once():
    # scr_PlayerSetForceRespawnPosition (RECOVERED 63D750 / 631C50, work/claude/extract_20261110/FINDINGS.md section 12):
    # the forced position serves one spawn, then the yaw slot is reset and the normal castle / tower point applies.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--test-force-respawn", "10000,300,-600,45", "--test-respawn",
                  "0", "--test-respawn-count", "2")
    spots = re.findall(r"respawned after [\d.]+s at \((-?\d+), (-?\d+), (-?\d+)\)", out)
    assert spots[0] == ("10000", "300", "-600") and len(spots) == 2 and spots[1] != spots[0], (spots, out[-1500:])
    # the second spawn is the normal castle placement: inside the sligB gcmoB_001 box area (RECOVERED 712BD0)
    x, _, z = map(int, spots[1])
    assert ((x - 16410.8) ** 2 + (z + 4130.0) ** 2) ** 0.5 < 1475, spots  # within the rotated box (half 983 x 1097)


def test_tower_build_with_gimmick_key():
    from unittest.mock import patch

    # No opponent: at the x100 run speed the bot reaches tower 1 and its hits interrupt building (separate rule).
    with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {"HW_TRACE_ACTIONS": "1"}):
        save = Path(tmp) / "profile.json"
        args = (SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-build", "1", "--save-file", save)
        out, _ = shot(*args)
        assert "play: tower textures 30/30 material references resolved" in out, out
        assert re.findall(r"tower prop: .+", out) == ["tower prop: cwea610 (puffs 1)", "tower prop: weapon (puffs 0)"], out
        # A level-5 fighter with ordinary gear still uses the wooden hammer.
        high_level, _ = shot(*args, "--level", "5")
        assert "tower prop: cwea610 (puffs 1)" in high_level, high_level

        # Preserve an instance's Construction Speed Up buff through the ordinary profile save path.
        save.write_text(json.dumps({"version": 2, "items": [{"uid": "u1", "id": "ITEM_WEPON_0070",
                                                             "buffs": ["Buff_MonumentUp_00"]}],
                                    "loadouts": {"warrior": {"weapon": "u1"}}}), encoding="utf-8")
        saved = run("--save-file", save, "--grant", "ITEM_HEAD_0170")
        assert saved.returncode == 0, saved.stdout + saved.stderr
        assert json.loads(save.read_text(encoding="utf-8"))["items"][0]["buffs"] == ["Buff_MonumentUp_00"]
        gold, _ = shot(*args)
        assert re.findall(r"tower prop: .+", gold) == ["tower prop: cwea600 (puffs 1)", "tower prop: weapon (puffs 0)"], gold
        assert 8.1 < float(re.search(r"held gimmick ([\d.]+)s", gold).group(1)) < 8.7, gold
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
    # All sligB placements with models are drawn. The White gate opens for the White player who holds the gimmick key
    # (E) in its box and walks out; walking into it without E leaves it shut and the door blocks (OBSERVED in Revival:
    # "[E] Open castle gate", shut for 37 s until E, work/claude/goal/video/gate_open). Shut doors are swept in
    # sub-steps so a run step (26 units) cannot tunnel through the panel.
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--yaw", "66.6", "--simulate", "7", "--simulate-gimmick")
    assert "75 stage gimmicks drawn, 60 with collision, 14 built by the stage script, 2 gates, 0 untextured" in out, out
    assert "gate: White open action" in out, out[-1500:]
    m = re.search(r"after 7.0s: \((-?\d+), (-?\d+), (-?\d+)\) ground", out)
    assert m and int(m.group(1)) < 14000, out  # outside the White gate (ggat01_002 at x 14367)
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--yaw", "66.6", "--simulate", "7", size="160x120")
    assert "gate: White open action" not in out, out[-1500:]
    m = re.search(r"after 7.0s: \((-?\d+), (-?\d+), (-?\d+)\) ground", out)
    assert m and int(m.group(1)) > 14400, out  # held at the shut door (panel x 14184..14511)


HIT = re.compile(r"hit: (\S+) (\S+) (\S+) -> (\S+) ([\d.]+) damage \((front|back)(, guarded)?\), hp ([\d.]+)/(\d+)")


def test_attack_combo_defeats_opponent():
    # Left-click chain attack1..attack6 (H_attack_07/08 do not exist) against a standing Black warrior.
    # Warrior Lvl1 + starter items vs the same: PlayerDamageParam DamagePower(attack 150, defense 170) = 9.39 x
    # damageRate_ (H_attack_01 1.0, _02 0.7, ...).
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "250", "--passive-opponents",
                   "--test-attack", "30")
    hits = HIT.findall(out)
    assert hits and "was defeated by Player" in out, out
    rates = {"attack1": 1.0, "attack2": 0.7, "attack3": 0.8, "attack4": 1.0, "attack5": 0.8, "attack6": 1.1}
    for who, action, hit, target, dmg, side, guarded, hp, hpmax in hits:
        assert who == "Player" and side == "front" and not guarded and hpmax == "80", out
        base = damage_power(WARRIOR_ATTACK, WARRIOR_DEFENSE)
        assert hit == "H_attack_0" + action[-1] and abs(float(dmg) - base * rates[action]) < 0.02, (action, dmg)
    assert [h[1] for h in hits[:6]] == list(rates), [h[1] for h in hits]  # one full chain before restarting
    back = float(re.search(r"opponent back after ([\d.]+)s", out).group(1))
    # The original versus mission (cam_WARS_Forest CM:mission00.nut) calls
    # scr_SetRebirthTime(SCR_REBIRTH_TARGET_BLACK, SCR_REBIRTH_TYPE_SPECIAL, 26): the Black bot returns after 26 s.
    assert 25.5 < back < 26.5 and re.search(r"\S+ respawned at gcmo", out), out
    assert "mission running=0 result=- kills W1 B0 rebirth W7 B26" in out, out
    cues = int(re.search(r"(\d+) sound cues requested", out).group(1))
    assert cues >= 14, cues  # BGM10001 + a PlayGameAttackSe per swing + die sounds (action script events)


def test_guard_reduces_frontal_damage():
    # The bot attacks the player; a held guard (Space, HitState GUARD) scales a front hit by
    # GuardDamageCoef(GuardLvl 150, 9.39) = 0.301 -> 2.83; unguarded attack1 hits do 9.39 (levels with starter items).
    guard, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "250", "--test-guard", "6")
    idle, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "250", "--test-idle", "6")
    g = [h for h in HIT.findall(guard) if h[3] == "Player"]
    i = [h for h in HIT.findall(idle) if h[3] == "Player"]
    assert g and all(h[6] for h in g), guard
    base = damage_power(WARRIOR_ATTACK, WARRIOR_DEFENSE)
    guarded = base * guard_coef(WARRIOR_GUARD, base)
    assert any(h[1] == "attack1" and abs(float(h[4]) - guarded) < 0.03 for h in g), (guarded, g)
    assert i and not any(h[6] for h in i) and any(h[1] == "attack1" and abs(float(h[4]) - base) < 0.02 for h in i), i
    hp = lambda out: float(re.search(r"test-defend: player hp [\d.]+ -> ([\d.]+)", out).group(1))
    assert hp(guard) > hp(idle) + 15, (hp(guard), hp(idle))


def test_back_attacks_defeat_player_then_respawn_menu():
    # From behind, damage doubles (PlayerBasicParam backAttackCoef_ 2); 80 HP falls and the respawn menu appears.
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "-250", "--test-idle", "20",
                   size="640x360")
    hits = [h for h in HIT.findall(out) if h[3] == "Player"]
    assert hits and all(h[5] == "back" for h in hits), out
    back = 2 * damage_power(WARRIOR_ATTACK, WARRIOR_DEFENSE)
    assert any(h[1] == "attack1" and abs(float(h[4]) - back) < 0.03 for h in hits), (back, hits)
    assert "Player was defeated by" in out and re.search(r"Player \(White\) (dying|dead) Lv\d hp 0\.0", out), out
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
    # MESSAGE_GAME_SET_WIN_WHITE reaches the mission script's own callback (miscb_GameSetWinWhite).
    assert "script> Game Set Win White!" in out and "mission running=0 result=clear" in out, out
    yellow = sum(1 for r_, g, b in px if r_ > 200 and g > 160 and b < 110)  # VICTORY banner
    assert yellow > 30, yellow


def test_six_classes_load_from_data():
    # PlayerJobParam classes with ItemSetting initialEquipment_ (first set whose items exist in 1.70), stats and
    # player_<class>.json actions. Expected sets/HP/items are read from the data tables by hand.
    want = {
        "warrior": ("EquipmentSet01", "weapon cwea000, shield cshi060", 80),
        "berserker": ("EquipmentSet07", "weapon cwea000, shield cwea000", 60),
        "mage": ("EquipmentSet25", "weapon cwea420, shield none", 60),
        "cleric": ("EquipmentSet17", "weapon cwea291, shield cshi060", 65),
        "engineer": ("EquipmentSet23", "weapon cwea291, shield cshi060", 60),
        "sylph": ("EquipmentSet31", "weapon cwea420, shield none", 60),
    }
    for cls, (eqset, items, hp) in want.items():
        out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--class", cls, size="160x120")
        assert f"{cls} equipment from ItemSetting {eqset}" in out, (cls, out[-2000:])
        assert re.search(rf"White {cls} \(Player\) profile .*{items}, HP {hp}\b", out), (cls, out[-2000:])
        assert len(covered(px)) > 1000, cls


def test_berserker_chain_uses_its_hit_table():
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "berserker", "--opponent-near", "250",
                  "--passive-opponents", "--test-attack", "30")
    hits = HIT.findall(out)
    assert hits and "was defeated by Player" in out, out[-2000:]
    # attackN opens H_Battack_0N with its weapon side(s); attacks 5 and 6 open both L and R volumes at once, and
    # whichever volume touches first strikes (one strike per target per Hit command).
    assert [h[2][:-1] for h in hits[:6]] == [f"H_Battack_0{n}" for n in range(1, 7)], [h[2] for h in hits[:6]]
    assert [h[2][-1] for h in hits[:4]] == ["L", "R", "L", "R"], [h[2] for h in hits[:4]]


def test_mage_fireball_projectiles():
    # Mage shot (RT / the shot button, held): fire_ball_start -> fire_ball_shot_weak (no fire enchant; Codex 6AF990)
    # (MagicShot H_fire_ball_weak, JsonBulletParam) flies 600 units to the warrior. MAGIC damage =
    # DamagePower(MagicDamageAttackLvl 100 + 50, MagicDamageDefenseLvl 50 + 70) x damageRate_ 0.72.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "mage", "--opponent-near", "600",
                  "--passive-opponents", "--test-shot", "40")
    hits = HIT.findall(out)
    assert hits and "was defeated by Player" in out, out[-2000:]
    assert all(h[1] == "fire_ball_shot_weak" and h[2] == "H_fire_ball_weak" for h in hits), hits[:3]
    expected = damage_power(150, 120) * 0.72
    assert all(abs(float(h[4]) - expected) < 0.02 for h in hits), (expected, [h[4] for h in hits[:3]])


def test_sylph_inherits_mage_attack():
    # INFERRED class inheritance: player_sylph.json has no attack; with player_mage.json as its base the sylph
    # fires H_fire_ball_weak with its own (lower) MagicDamageAttackLvl.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "sylph", "--opponent-near", "600",
                  "--passive-opponents", "--test-shot", "40", size="160x120")
    hits = HIT.findall(out)
    assert hits and all(h[2] == "H_fire_ball_weak" for h in hits) and "was defeated by Player" in out, out[-2000:]


def test_skills_cost_ap_and_cool_down():
    # Warrior slot A = SKILL_W_SMASH (SkillObtainingPattern pat000 order; PlayerSkillParam costAP_ 35, coolTime_ 1.2);
    # warrior Lvl1 ApMax 60. Smash hits with H_Smash02 (damageRate_ 2.0 x DamagePower(150, 170) = 18.78).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "200", "--passive-opponents",
                  "--test-skill", "1")
    uses = re.findall(r"skill: Player uses Smash \(SKILL_W_SMASH\), AP -35 -> (\d+), cool 1.2s", out)
    assert uses and uses[0] == "25", out[-2000:]
    assert len(uses) <= 3, uses  # AP 60 recovering 5.5/s cannot pay 35 every 0.5 s
    smash = re.search(r"hit: Player smash H_Smash02 -> \S+ ([\d.]+) damage", out)
    assert smash and abs(float(smash.group(1)) - 2 * damage_power(WARRIOR_ATTACK, WARRIOR_DEFENSE)) < 0.02, out[-2000:]
    # Cleric Healing (Codex, docs/CLERIC_HEAL_RECOVERY.md): restores an injured, living recipient to full HP. The
    # cleric is wounded by a 2000-unit fall first (fall damage 54.3 -> 10.7/65), then heals itself with a short tap (a
    # cast lasts while its key is held: the 6-second press train would let HP regenerate before the cast lands).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--class", "cleric", "--test-fall", "2000",
                  "--test-skill", "1", "--test-skill-hold", "0.3")
    assert "uses Healing (SKILL_C_HEALING), AP -20" in out, out[-2000:]
    assert re.search(r"heal: Player heals Player [\d.]+ -> 65\.0", out), out[-2000:]


def test_siege_weapons_fire():
    # Built Ballista/Cannon placements can be mounted (E) and fired (gimShot): H_Ballista_Mv / H_catapult_ball shells
    # (JsonBulletParam) exploding as H_Ballista_Ep / H_catapult. Reload and straight flight are placeholders.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-siege-weapon", "Ballista",
                  size="160x120")
    assert "siege: Ballista fired H_Ballista_Mv" in out, out[-1500:]
    assert re.search(r"gimmick hit: Player H_Ballista_Mv -> castle gcmoA_001 6\.0 damage", out), out[-1500:]
    assert "explosion: Player H_Ballista_Ep" in out, out[-1500:]
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-siege-weapon", "Cannon",
                  size="160x120")
    assert "siege: Cannon fired H_catapult_ball" in out and "explosion: Player H_catapult" in out, out[-1500:]


def test_build_siege_weapons():
    # Materials piles (modelName2_) are built by holding the gimmick key: prototypes_ Ballista buildPoint_ 2400 /
    # Cannon 3200 at warrior ConstructSpeed 100/s -> 24 s / 32 s; BuildBallista/BuildCannon OfflineExp 20 -> Lvl2.
    for kind, secs in (("Ballista", 24.0), ("Cannon", 32.0)):
        out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-build-siege", kind, size="160x120")
        held = float(re.search(r"test-build-siege: held ([\d.]+)s", out).group(1))
        assert re.search(rf"built {kind} \S+ by Player", out) and abs(held - secs) < 1.1, (kind, held, out[-1500:])
        assert "level up: Player Lvl2" in out, out[-1500:]


def test_blownoff():
    # H_Smash02 blowRadius_ 220, blowRate_ 2.3: blownoff with the native launch (300 x 2.3 + 1600 = 2290 units/s),
    # half gravity while rising and g = 14000 (0x699040): apex ~375, ~0.56 s in the air, then "land".
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "200", "--passive-opponents",
                  "--test-skill", "1", size="160x120")
    m = re.search(r"landed: ([\d.]+)s in the air, rose (\d+), carried (\d+) units", out)
    assert "H_Smash02" in out and m, out[-1500:]
    assert 0.4 < float(m.group(1)) < 0.7 and 250 < int(m.group(2)) < 420, m.group(0)


def test_fall_damage():
    # PlayerBasicParam fallDamageDistance_ 1010 -> fallDamageHp_ 20 ... fallDamageDistanceMax_ 6200 -> 200 (linear):
    # a 2000-unit fall costs 20 + 180 x 990 / 5190 = 54.3; under 1010 costs nothing.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-fall", "2000", size="160x120")
    assert "fall damage: Player fell 2000, 54.3 damage" in out, out[-1500:]
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-fall", "900", size="160x120")
    assert "fall damage" not in out and "test-fall: hp 80.0" in out, out[-1500:]


def test_boost_regeneration():
    # Warrior Lvl1: HpRecoverSpeed 1.8 / ApRecoverSpeed 4.5 per second, then after 3.5 s (Hp/ApBoostRecoverStartSec)
    # HpBoostRecoverSpeed 30 / ApBoostRecoverSpeed 25 per second.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-regen", size="160x120")
    v = {int(t): (float(h), float(a)) for t, h, a in re.findall(r"test-regen: t (\d+)s hp ([\d.]+) ap ([\d.]+)", out)}
    assert abs(v[3][0] - 15.4) < 0.2 and abs(v[3][1] - 13.5) < 0.2, v
    assert abs(v[5][0] - v[4][0] - 30) < 0.5 and abs(v[5][1] - v[4][1] - 25) < 0.5, v


def test_area_spell():
    # Mage skill B LightningStrike: cast_start -> cast -> cast_end, then H_lightning_strike (MAGIC, damageRate_ 5.9,
    # blowRadius_ 240) explodes at the (placeholder) target: the enemy in front. 400 in front: since the recovered
    # castle-area spawn and facing (work/claude/extract_20261110/FINDINGS.md section 13) the player starts at
    # (15747, -3690) facing param1_ -65. The key is held (as a player does) until the marker, moving out from the
    # caster, is 400 away, i.e. on the opponent, then released.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "mage", "--opponent-near", "400",
                  "--passive-opponents", "--test-skill", "2", "--test-skill-release-at", "400", size="160x120")
    assert "skill: Player casts H_lightning_strike" in out, out[-1500:]
    assert re.search(r"hit: Player cast_end_lightning_strike H_lightning_strike -> .* damage", out), out[-1500:]
    assert " landed: " in out, out[-1500:]


def test_effective_skill_cost():
    # 693950 (docs/NATIVE_GAPS_2026-11-08.md section 2): job styles 1 / 3 / 5 (Berserker, Engineer, Sylph) pay a skill's
    # weakCostAP_ when it is positive: Dispel costs a Cleric 25 AP and an Engineer 40.
    for cls, cost in (("cleric", 25), ("engineer", 40)):
        out, _ = shot(DATA / "stage/mini/sligB.bres", "--play", "--class", cls, "--skills", "Dispel", "--countdown", "0",
                      "--opponents", "0", "--test-skill", "1", size="160x90")
        assert f"Player uses Dispel (SKILL_C_DISPEL), AP -{cost} ->" in out, (cls, out[-800:])


def test_buff_and_rush_skills():
    # Chosen skills (--skills) replace the slot pattern. Fury (berserker B): furyDuration_ 7 s, attack level 600,
    # H_Fury from the fury action. Super Guard (warrior B): 24 s at guard level 500. Rush (warrior A): rush_pre ->
    # rush, straight ahead at rushSpeed_ 1600 for rushDuration_ 4.5 s (~7200 units when unobstructed).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "berserker", "--skills", "Fury",
                  "--opponent-near", "200", "--passive-opponents", "--test-skill", "2", size="160x120")
    assert "buff: Player Fury 7 s (attack level 600, HP 9.0/s, AP 3.2/s)" in out and "H_Fury" in out, out[-1500:]
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--skills", "SuperGuard", "--opponents", "0",
                  "--test-skill", "2", size="160x120")
    assert "buff: Player Super Guard 24 s (guard level 500)" in out, out[-1500:]
    # Rushed from outside the castle: the shut gate now blocks a charge from inside (door sweep, 2026-11-15), so the
    # player first walks out through the gate holding E.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--skills", "Rush", "--opponents", "0", "--yaw", "66.6",
                  "--simulate", "7", "--simulate-gimmick", "--test-skill", "1", size="160x120")
    m = re.search(r"rush: Player ran (\d+) units", out)
    assert m and int(m.group(1)) > 1500, out[-1500:]


def test_effects_parse_and_play():
    # All 255 .gfx effects parse (node tree, class records, curves; docs/GFX_FORMAT.md). Texture names resolve
    # except hud10_bug_0.gfx's (an unused HUD file whose textures are not in the archive).
    r = run("--gfx-check")
    assert r.returncode == 0 and "255 effects parsed, 0 failed" in r.stdout and "10 textures missing" in r.stdout, r.stdout
    assert all("hud10_bug_0" in line for line in r.stdout.splitlines() if "not in the archive" in line), r.stdout
    # ef_Cdus02c (dust burst: clouds + pebbles) plays as camera-facing sprites (field meanings INFERRED).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-effect", "Cdus02c", size="160x120")
    m = re.search(r"test-effect: Cdus02c spawned (\d+), peak sprites (\d+)", out)
    assert m and int(m.group(2)) >= 10, out[-1500:]


def test_ultimate_weapon_robot():
    # Engineer team skill Ultimate Weapon: the gimmick_robot (grob01) with GimmickModelParam prototypes_ Robot hp_
    # 3100, resistPhysics_ 0.92, resistMagic_ 0.75; the player's attack button runs its Attack1..7 chain (H_rob_*).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "engineer", "--opponent-near", "400",
                  "--passive-opponents", "--test-robot", size="160x120")
    assert "robot: Player summons the Ultimate Weapon (HP 3100, resist x0.92 physical / x0.75 magic)" in out, out[-1500:]
    assert re.search(r"hit: Robot attack1 H_rob_attack_01 -> ", out) and "was defeated by Robot" in out, out[-1500:]


def test_charge_attack_levels():
    # Warrior Charge Attack (A): held through charge_attack_pre_lv1..lv5, released into charge_attack_exec_lv5
    # (H_Power05, damageRate_ 9.9). Level timing is a placeholder (one play of the looping charge clip per level).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--skills", "ChargeAttack", "--opponent-near", "200",
                  "--passive-opponents", "--test-skill", "1", size="160x120")
    assert "charge: Player level 5" in out and "charge: Player releases level 5" in out, out[-1500:]
    assert "hit: Player charge_attack_exec_lv5 H_Power05" in out, out[-1500:]


def test_rocketman():
    # Warrior Rocketman (B): rocketman_begin -> exec (takeoff 1980 up, 2800 ahead, gravity / 1.5, ceiling +280) ->
    # end -> rocketman_bomb on landing. Airtime ~0.42 s -> ~1180 units.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--skills", "Rocketman", "--opponents", "0",
                  "--test-skill", "2", size="160x120")
    m = re.search(r"rocketman: Player landed (\d+) units away", out)
    assert m and 800 < int(m.group(1)) < 1600, out[-1500:]


def test_double_spinning_levels():
    # Berserker Double Spinning held: double_spinning_lv1 (H_DSpin01) repeats, lv2 (H_DSpin02) after
    # doubleSpinningChangeTime_ 1.5 s, double_spinning_end on release.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "berserker", "--opponent-near", "200",
                  "--passive-opponents", "--test-skill", "1", size="160x120")
    assert "H_DSpin01" in out, out[-1500:]
    m = re.search(r"spin: Player level 2 after ([\d.]+) s", out)
    assert m and abs(float(m.group(1)) - 1.5) < 0.1, out[-1500:]


def test_engineer_repair():
    # Engineer Repair (skill A): repair_begin -> repair_loop while held; repairSpeed_ 400 durability per second goes
    # to the nearest damaged own gimmick in reach (here the own castle, damaged by 3000 for the test).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "engineer", "--opponents", "0",
                  "--test-place", "own-castle", "--test-skill", "1", size="160x120")
    hp = [int(v) for v in re.findall(r"repair: Player repairs own castle, (\d+)/\d+", out)]
    assert len(hp) >= 2 and all(abs(b - a - 400) <= 15 for a, b in zip(hp, hp[1:])), (hp, out[-1500:])
    assert "SKILL_E_REPAIR effect not implemented" not in out, out[-1500:]


def test_enchant():
    # Mage EnchantFire (skill A), as the PC help describes it (PXCMA01121 "click the skill icon to begin casting, pick
    # an ally with directional keys, and initiate with [MOUSE1]"): a second press launches it on the picked ally,
    # the caster by default. A self-enchant lasts until death (TXCMA01111); an ally's lasts enchantDuration_ 30 s.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "mage", "--allies", "1", "--opponents", "0",
                  "--test-skill", "1", size="160x120")
    assert "enchant: Player gives Player enc_fire_attack until death" in out, out[-1500:]
    assert "enchant glow: Player E_enc_fire" in out, out[-1500:]  # the lasting weapon effect (Senf02c on RightWeapon)
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "mage", "--allies", "1", "--opponents", "0",
                  "--test-skill", "1", "--test-enchant-ally", size="160x120")
    m = re.search(r"enchant: Player gives (\S+) enc_fire_attack for 30 s", out)
    assert m and m.group(1) != "Player", out[-1500:]
    assert f"enchant glow: {m.group(1)} E_enc_fire" in out, out[-1500:]
    # Super Enchant Attack (PXTIP00020): Warriors and Clerics press [specialAttack] while enchanted; the enchant is
    # used up. The combo's sixth swing stays an ordinary attack.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "200", "--passive-opponents",
                  "--test-enchant", "enc_fire_attack", "--test-special-attack", size="160x120")
    assert "launches the Super Enchant Attack enc_fire_attack (enchant used up)" in out, out[-1500:]
    assert "hit: Player enc_fire_attack H_enc_fire_attack_01" in out and "enchant glow: Player off" in out, out[-1500:]
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "200", "--passive-opponents",
                  "--test-enchant", "enc_wind_attack", "--test-attack", "6", size="160x120")
    # Wind-enchanted swings stagger (TXCMA01061), pushing the target away; no enc_wind_attack in the combo.
    assert "hit: Player attack1 H_attack_01" in out and "enc_wind_attack H_enc" not in out, out[-1500:]
    assert re.search(r"hit: Player attack1 H_attack_01 .*\nreaction: \S+ reel_", out), out[-1500:]  # Wind: stagger


def test_cyclone_travels():
    # Sylph skill B Cyclone: H_MiniTornado_01 travels initialRate_ 400 units/s for livingTime_ 6 s and hits the same
    # enemy again after interval_ 60 frames (blowRadius_ 230 -> blownoff each time).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "sylph", "--opponent-near", "600",
                  "--passive-opponents", "--test-skill", "2", "--test-skill-hold", "0.3", size="160x120")
    assert "skill: Player casts H_MiniTornado_01 (400 units/s, 6 s)" in out, out[-1500:]
    assert len(re.findall(r"H_MiniTornado_01 -> \S+ [\d.]+ damage", out)) >= 2, out[-1500:]


def test_spell_cursor_steering():
    # Lightning Strike, as in Revival (user description) and the tutorial text PXCMA01202 ("Hold down the skill icon to
    # aim, then release! You can use right and left keys, too!"): while the key is held a ground marker moves out from
    # the caster along its facing at lightStrikeCursorSpeed_ 750/s; releasing casts there; left / right turn it; at
    # lightStrikeCursorDistLimit_ 2800 it casts by itself. Start distance and turn rate are ESTIMATES.
    def cast(*extra):
        out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "mage", "--opponents", "0", "--test-skill", "2",
                      *extra, size="160x120")
        m = re.search(r"skill: Player casts H_lightning_strike at \((-?\d+), (-?\d+), (-?\d+)\) \(aimed\) dist (\d+)", out)
        assert m, out[-1500:]
        return out, int(m.group(1)), int(m.group(3)), int(m.group(4))
    out, x1, z1, d = cast("--test-skill-release-at", "1200")  # released when the marker is 1200 out
    assert 1190 <= d <= 1240 and "reached 2800" not in out, (d, out[-800:])
    out, _, _, d = cast("--test-skill-release-at", "9000")  # held past the reach: casts by itself at the limit
    assert "spell cursor: Player reached 2800, casting" in out and abs(d - 2800) <= 5, (d, out[-800:])
    out, x2, z2, d = cast("--test-skill-release-at", "1200", "--test-skill-steer")  # held right: the marker turns
    assert 1190 <= d <= 1240 and math.hypot(x2 - x1, z2 - z1) > 150, (x1, z1, x2, z2)


def test_ladder_climb():
    # Ladder prototype buildPoint_ -> built by holding E; gimmick_ladder Appear swaps chit#0 (pile, collisionName0_)
    # for chit#1 (ladder ramp, collisionName1_). On sligB glad01_001 the ramp reaches the castle wall top (y ~700).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-build-siege", "Ladder",
                  size="160x120")
    assert re.search(r"built Ladder \S+ by Player", out) and "level up: Player Lvl2" in out, out[-1500:]
    m = re.search(r"ladder-climb: \S+ from y (\d+) reached y (\d+)", out)
    assert m and int(m.group(2)) - int(m.group(1)) > 550, out[-1500:]


def test_battering_ram():
    # BatteringRam prototype buildPoint_ 2700 -> 27 s; mounted it moves with its rider and left click slams
    # H_battering_ram (radius_ 200, gimmickDamageRate_ 65, center_ z 300) into the gate until it breaks.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--test-build-siege", "BatteringRam",
                  size="160x120")
    assert re.search(r"built BatteringRam \S+ by Player \(2700 points\)", out), out[-1500:]
    assert "H_battering_ram -> Black gate" in out and "test-ram: enemy gate broken" in out, out[-1500:]


def test_hit_kind_reactions():
    # PlayerHitParam kind_ -> reaction (inferred): H_DSpin01 DAMAGE_REEL -> reel_<dir>; H_Stone01 DAMAGE_FAINT -> faint.
    # The Sha00DamageReel* clips loop; the reel lasts one clip play (placeholder) and then control returns.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--class", "berserker", "--opponent-near", "200",
                  "--passive-opponents", "--test-skill", "1", size="160x120")
    assert re.search(r"reaction: \S+ reel_(front|back|left|right)", out), out[-1500:]
    assert re.search(r"\(Black\) alive Lv\d hp [\d.]+/80 action stand", out), out[-1500:]
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "600", "--passive-opponents",
                  "--test-skill", "2", size="160x120")
    assert "H_Stone01" in out and re.search(r"\(Black\) alive Lv\d hp [\d.]+/80 action faint", out), out[-1500:]


def test_difficulty_damage_rate():
    # GameEnvironment difficulty_ NORMAL WhiteNormalDamageRate 0.85 (read as damage received): 9.39 -> 7.98.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--difficulty", "NORMAL", "--opponent-near", "250",
                  "--test-idle", "3", size="160x120")
    assert "difficulty NORMAL: damage taken White x0.85 Black x1.00" in out, out[-2000:]
    m = re.search(r"hit: \S+ attack1 H_attack_01 -> Player ([\d.]+) damage", out)
    assert m and abs(float(m.group(1)) - 0.85 * damage_power(WARRIOR_ATTACK, WARRIOR_DEFENSE)) < 0.02, out[-2000:]


def test_in_match_level_up():
    # PlayerLevelUpParam OfflineExp: BuildMonument 10, DamageCastleGate 5 per 500, BreakCastleGate 100; Level2 at 20
    # cumulative exp; stats switch to PlayerJobParam warriorParam_ Lvl2 (HpMax 95).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--allies", "3", "--test-match", "900",
                  "--test-match-log", "900", size="160x120")
    assert re.search(r"level up: \S+ Lvl2 \(exp 2\d, HP \d+/95\)", out), out[-3000:]
    assert re.search(r"level up: \S+ Lvl3 ", out), out[-3000:]


def test_minimap_markers_on_sligb():
    # minimap_sligB.dds with markers (64 units/px about the origin, verified on sligB/sseaB): the player marker
    # (0xffd040) is drawn inside the minimap panel in the top-right corner, near the White castle.
    from PIL import Image
    # Text HUD: the square panel; original HUD: the same map inside its map ring (centre 1163, 104, radius 68: the
    # HUD -> MapSet -> map_map clip positions).
    for hud, box in (("text", (1280 - 12 - 259, 100, 1280 - 12, 100 + 259)), ("original", (1095, 36, 1231, 172))):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "m.bmp"
            r = run(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--size", "1280x720", "--screenshot", out,
                    "--hud", hud)
            assert r.returncode == 0, r.stdout + r.stderr
            im = Image.open(out).convert("RGB")
            im.load()
        panel = im.crop(box)
        xs = [i % panel.width for i, p in enumerate(panel.getdata()) if p[0] > 230 and 190 < p[1] < 225 and p[2] < 100]
        assert len(xs) > 10, (hud, len(xs))
        if hud == "text":
            assert sum(xs) / len(xs) > panel.width * 0.8, (hud, sum(xs) / len(xs))  # White castle at x +17349: right
            continue
        # Original HUD: the map inside the movie, player-centred and turned so the camera's forward is up (as the
        # clone's): the player arrow (mapI_me) at the ring centre, the own castle crown (mapI_cas_Bm, blue) just
        # below it at the spawn, and the north marker (mapI_directionSet) on the right of the ring like the clone's.
        assert abs(sum(xs) / len(xs) - panel.width / 2) < 12, (hud, sum(xs) / len(xs))
        blue = [(i % panel.width, i // panel.width) for i, p in enumerate(panel.getdata()) if p[2] > 180 and p[0] < 90 and p[1] < 140]
        assert len(blue) > 40 and abs(sum(x for x, _ in blue) / len(blue) - panel.width / 2) < 15, len(blue)
        ring = im.crop((1222, 118, 1250, 152))  # "N" just outside the ring on the right
        assert sum(1 for p in ring.getdata() if min(p) > 200) > 15, "north marker not on the right"


def test_title_screen():
    # --ui title: UI_main logo.dds over UI_menu_bg menu_bg_I14F.dds; castle-war stages from gemini_stage_table
    # (non-EXTRA ids with a mini stage file); class names TXSTN*, "Class" TXMRT00032, "Start" TXMIC00003.
    out, px = shot("--ui", "title", size="640x360")
    assert "title: 11 castle-war stages" in out, out
    assert len(set(px)) > 5000, len(set(px))  # photographic backdrop and logo, not a flat fill


def test_ally_bot_wins_match():
    # Three White ally bots (placeholder AI) build the neutral towers, follow the navmesh across sligB, break the
    # Black gate (hp_ 15000) and destroy the Black castle monument before PlayTime 900 ends; the in-match mission
    # script receives the win and reports "clear". (One Lvl1 bot alone only wins on time-up durability.)
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--allies", "3", "--test-match", "900",
                  "--test-match-log", "900", size="160x120")
    assert "Black gate broken by" in out and "game set: White wins (castle monument destroyed)" in out, out[-3000:]
    assert re.search(r"tower \d is now White", out), out[-3000:]  # builds neutral towers on the way (hold gimmick)
    assert "script> Game Set Win White!" in out and "result=clear" in out, out[-3000:]
    t = float(re.search(r"test-match: match over after ([\d.]+)s", out).group(1))
    assert t < 900, t  # before PlayTime 900 runs out


def test_rebirth_default_without_mission():
    # Without a mission script the mode's seed applies: GameEnvironment modeSetting_ Mode_Wars GameSeedSetting
    # "SinglePlay" -> seedSetting_ SinglePlay NormalRebirthTime 7 (replaces the 8 s RebirthTimer debug default).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "250", "--passive-opponents",
                  "--test-attack", "30", "--no-mission")
    back = float(re.search(r"opponent back after ([\d.]+)s", out).group(1))
    assert 6.5 < back < 7.5 and "rebirth W7 B7" in out and "NormalRebirthTime 7 s" in out, out


def test_enemy_gate_breaks():
    # Gate: prototypes_ CastleGate hp_ 15000, resistPhysics_ 0.4 (Lvl5 H_attack_01: 200 x 1.0 x 0.4 = 80 per hit).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--level", "5", "--test-siege", "gate")
    first = re.search(r"gimmick hit: Player H_attack_01 -> Black gate ([\d.]+) damage, hp (\d+)/15000", out)
    assert first and abs(float(first.group(1)) - 80) < 0.1, out
    assert "Black gate broken by Player" in out and "test-siege: gate fell" in out, out


def test_ui_flow_keyboard_to_skirmish_launch():
    # The original menu flow (UI_main/multiplay_true.sgfx driven from Data/json/menu/menuButtonParam.json), keyboard
    # only: title (Enter) -> Main Menu (mainWif) -> Play -> Single Player -> Skirmish Mode -> Normal -> stage list ->
    # 7th stage -> launch request. Sounds are the native SE_SYS table (RVA 0x13A1CD0): OK SE000050, cursor SE000000.
    # Skirmish first asks to play the tutorial (native dialog over the menu): Right, Enter = No.
    keys = ("enter,wait:90,enter,wait:60,down,wait:10,enter,wait:60,down,wait:10,enter,wait:60,right,wait:10,enter,"
            "wait:60,down,wait:10,enter,wait:60,right,wait:10,enter,wait:10")  # Rainbow -> Snowman (grid, as the clone)
    out, _ = shot("--ui", "flow", "--movie-advance", "45", "--movie-input", keys, size="320x180")
    opened = re.findall(r"^ui open (\w+)", out, re.M)
    assert opened == ["title", "mainWif", "gamePlay", "singlemode", "comlevel", "commenu"], opened
    assert "ui se SE_SYS_TITLE_START SE000050" in out and "ui se SE_SYS_OK SE000050" in out, out[-2000:]
    assert out.count("ui se SE_SYS_MOVE_CURSOR SE000000") == 4, out.count("ui se SE_SYS_MOVE_CURSOR SE000000")
    assert "ui call setBtnInfo(1, $TXMMA00031" in out  # PC main menu: "Update Information" in mainWif slot 1
    assert "ui call setBtnInfo(5, $TXMMA00008, , , true, false, 128" in out  # state 128 hides Download Content
    assert "input: final focus stage_select.right.buttons.button7" in out, out[-1500:]
    # Page 1 of the PC list (MenuNum order, column-major): button7 is Snowman (sligB), as in Happy Clone.
    assert "ui launch skirmish sligB ($TXCNA00907) --play --audio --difficulty COM_HARD" in out, out[-1500:]
    assert "as2 0 errors" in out


def test_ui_flow_controller_navigation():
    # Controller navigation: scripted XInput gamepad states (--pad-input) go through PadInput::Update, the same
    # translation as the live XInput poll (left stick / d-pad -> arrows, A 96, B 97, LB 100, RB 103). Title (A) ->
    # Main Menu -> Play -> (stick down) Single Player -> (d-pad down) Skirmish -> tutorial prompt (d-pad right, A = No)
    # -> Normal -> stage list: RB / LB turn pages, d-pad right moves in the grid, B returns to Skirmish Mode with
    # Normal still selected (cancel sound), A again, Snowman, A launches.
    pad = ("a,wait:90,a,wait:60,ldown,wait:10,a,wait:60,ddown,wait:10,a,wait:60,dright,wait:10,a,wait:60,ddown,"
           "wait:10,a,wait:60,rb,wait:20,lb,wait:20,dright,wait:10,b,wait:40,a,wait:60,dright,wait:10,a,wait:10")
    out, _ = shot("--ui", "flow", "--movie-advance", "45", "--pad-input", pad, size="320x180")
    for line in ("pad ldown -> key down down", "pad ddown -> key down down", "pad dright -> key right down",
                 "pad a -> key a down", "pad b -> key b down", "pad rb -> key rb down", "pad lb -> key lb down"):
        assert line in out, (line, out[-2000:])
    opened = re.findall(r"^ui open (\w+)", out, re.M)
    assert opened == ["title", "mainWif", "gamePlay", "singlemode", "comlevel", "commenu", "comlevel", "commenu"], opened
    assert "ui dialog closed: no" in out
    assert "ui select commenu stage 0 sforA" in out  # RB: page 2
    assert "ui se SE_SYS_CANCEL SE000100" in out and out.count("ui select comlevel 1 $TXMCT00010") >= 2
    assert out.count("ui se SE_SYS_MOVE_CURSOR SE000000") >= 6 and "ui se SE_SYS_OK SE000050" in out
    assert "ui launch skirmish sligB ($TXCNA00907) --play --audio --difficulty COM_HARD" in out, out[-1500:]
    assert "input: final focus stage_select.right.buttons.button7" in out and "as2 0 errors" in out


def test_ui_flow_cancel_returns_and_restores_selection():
    # Esc on the stage list returns to Skirmish Mode with its previous selection (Normal), with the cancel sound.
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_comlevel", "--movie-advance", "30", "--movie-input",
                  "down,enter,wait:60,esc,wait:30", "--movie-get", "selectBtnIndex", size="320x180")
    assert "ui se SE_SYS_CANCEL SE000100" in out and "ui action commenu[0] BTN[0]" in out, out[-1500:]
    assert re.findall(r"^ui open (\w+)", out, re.M) == ["comlevel", "commenu", "comlevel"], out[-1500:]
    assert "movie get selectBtnIndex = 1" in out and "input: final focus menu.button.button2" in out, out[-800:]


def test_ui_clik_focus_and_labels():
    # CLIK components get onLoad (configUI -> initialized) and the controller's labels; focus moves clear the old
    # button's `focused` bit (ToInt32 wrap: 4294967295 ^ 1 = -2); the movie's own selectBtn(1) is overridden.
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_comlevel", "--movie-advance", "30", "--movie-input",
                  "down,enter,wait:60,down,down,wait:30", "--movie-get", "stage_select.right.buttons.button1.focused",
                  "--movie-get", "stage_select.right.buttons.button3.focused", "--movie-get",
                  "menu.button.button1.initialized", "--movie-get", "stage_select.right.buttons.button1.textField.text",
                  "--movie-get", "stage_select.mapinfo.textfield3.text", size="320x180")
    assert "stage_select.right.buttons.button1.focused = 0" in out and "button3.focused = 1" in out, out[-900:]
    assert "menu.button.button1.initialized = true" in out
    assert "stage_select.right.buttons.button1.textField.text = $TXCNA00902" in out  # Rainbow (MenuNum 1)
    assert "stage_select.mapinfo.textfield3.text = 15" in out  # PlayTime 900 -> 15 : 00


def test_ui_key_glyphs_and_tokens():
    # Imported key help (../UI_keyhelp2/keyhelp2.swf#keyhelp) shows #TXCKH00021 with keyboard key caps for the pad
    # glyphs (button_a -> key_enter ...); PC [action] tokens expand through KeyboardCustomize -> KEYNAME_*.
    out, px = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "90", "--movie-get",
                   "menu.keyhelp.keyHelp.btn1.text1.style_select_textField.text", "--movie-string", "PXTIP00014",
                   "--movie-string", "PXTBA00242", size="1280x720")
    assert "movie import ../UI_keyhelp2/keyhelp2.swf#keyhelp -> 573" in out, out[:1500]
    # PC key help is one key-help button per pair (Happy Clone: "X Treasure Map / Enter Accept / Esc Back"):
    # #TXCKH00021 is split into TXK strings and passed right to left (str1 = rightmost).
    assert "ui call setKeyHelpString(#TXKBB00001, #TXKAB00001, #TXKXB00001)" in out, out[-1500:]
    assert "style_select_textField.text = #TXKBB00001" in out
    # The account layer (Happy Clone's bindings by default): map TAB, guard/shot MOUSE2.
    assert "PXTIP00014 = Press the [ TAB ] button" in out and "[ MOUSE1 ] while guarding with [ MOUSE2 ]" in out, out[-600:]
    for key in ("PXTIP00014 = ", "PXTBA00242 = "):  # no literal pad / action tokens ([A], [mapMenu] ...) left
        line = next(l for l in out.splitlines() if key in l)
        assert not re.search(r"\[(A|B|X|Y|LB|RB|LT|RT|[a-z]\w*)\]", line), line
    # Key caps are light grey bitmaps inside the black key-help bar (x 900..1220, y 650..680)
    caps = [p for i, p in enumerate(px) if 900 <= i % 1280 <= 1220 and 650 <= i // 1280 <= 680 and min(p) > 170 and
            max(p) - min(p) < 25]
    assert len(caps) > 300, len(caps)


def test_ui_original_fonts_filters_and_states():
    # Font_en.sgfx DefineFont3 glyphs (FOT-ComicReggae Std B behind gfxfontlib's $CommicRaggae), drop-shadow filters
    # (black outlines) and CLIK button states: unselected main-menu buttons show white labels, as in Happy Clone.
    out, px = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "90", size="1280x720")
    assert "font FOT-ComicReggae Std B: 7853 glyphs" in out and "font FOT-Rowdy Std EB: 7846 glyphs" in out, out[:800]
    # gfxfontlib (UI_common/gfxfontlib.swf) is decoded by the import linker: its exported fonts bind to Font_en.
    assert "movie import ../UI_common/gfxfontlib.swf#$CommicRaggae" in out, out[:1500]
    assert "movie import ../UI_common/gfxfontlib.swf#$GeminiNewFont" in out, out[:1500]
    at = lambda x0, y0, x1, y1: [px[y * 1280 + x] for y in range(y0, y1) for x in range(x0, x1)]
    title = at(68, 50, 210, 80)  # "Main Menu": orange glyphs with a black outline
    assert sum(1 for p in title if p[0] > 220 and 120 < p[1] < 190 and p[2] < 60) > 150
    assert sum(1 for p in title if max(p) < 30) > 150
    label = at(115, 180, 330, 205)  # "Update Information" (unselected): white text, not the disabled frame
    assert sum(1 for p in label if min(p) > 225) > 250, sum(1 for p in label if min(p) > 225)
    # The drop-shadow outline against Happy Clone (v2_main.png, same screen): near-black outline pixels (max < 14; the
    # panel is ~ (18, 20, 18)) around "Main Menu" lie within 2 px of the clone's both ways (measured ~0.81 / 0.80);
    # with filters skipped (HW_NO_FILTERS) there is no outline at all.
    clone = _clone_px("v2_main.png")
    box = [(x, y) for y in range(48, 84) for x in range(60, 215)]
    outline = lambda pix: {(x, y) for x, y in box if max(pix[y * 1280 + x]) < 14}
    near = lambda a, b: sum(1 for x, y in a if any((x + i, y + j) in b for i in range(-2, 3) for j in range(-2, 3))) / max(1, len(a))
    ours, theirs = outline(px), outline(clone)
    assert len(theirs) > 300 and near(ours, theirs) > 0.7 and near(theirs, ours) > 0.7, (len(ours), len(theirs), near(ours, theirs), near(theirs, ours))
    _, off = _shot_env({"HW_NO_FILTERS": "1"}, "--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "90", size="1280x720")
    assert near(theirs, outline(off)) < 0.2, near(theirs, outline(off))


def test_ui_clone_matched_menus():
    # Fixes from the Happy Clone comparison (2026-11-01 captures, work/claude/goal/clone/): the Play menu shows its
    # icons (icon sprite frames 1..8) and Item Shop (state 256 cleared on PC); the stage list keeps its key help after
    # the panel rewinds to "start" (Flash rewind keeps instances placed again at the same depth).
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--movie-advance", "60", size="320x180")
    # Through the native wrappers (MenuController): state normalized (visible -> 0x10), icons via setBtnIcon (0..8).
    assert "setBtnInfo(0, $TXMMA00001, , , true, true, 16, 0, 0, 0)\nui call setBtnIcon(0, 1)" in out, out[-1500:]
    assert "setBtnInfo(2, $TXMIS00001, , , true, true, 16, 0, 0, 0)\nui call setBtnIcon(2, 8)" in out
    assert "setBtnInfo(5, $TXMMA00106, , , true, true, 16, 0, 0, 0)\nui call setBtnIcon(5, 4)" in out  # Item Shop
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_comlevel", "--movie-advance", "30", "--movie-input",
                  "down,enter,wait:60", "--movie-get", "stage_select.key.keyHelp.btn1.text1.style_select_textField.text",
                  size="320x180")
    assert "style_select_textField.text = #TXKBB00001" in out, out[-600:]
    assert "setKeyHelpString(#TXKBB00001, #TXKAB00001, #TXKYB00005)" in out  # Y Equip Item / Enter / Esc (clone)


def test_ui_stage_list_pages():
    # The PC stage list (Happy Clone, three pages): every gemini_stage_table stage with a MenuNum and a mini stage file,
    # by MenuNum, 11 per page through the movie's hsBeginPage pager; Page Down wraps 3 -> 1 and keeps the cursor index.
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_comlevel", "--movie-advance", "30", "--movie-input",
                  "down,enter,wait:60,down,down,pagedown,wait:20", "--movie-get",
                  "stage_select.right.buttons.hsPager.pageText.text", "--movie-get",
                  "stage_select.right.buttons.button1.textField.text", size="320x180")
    assert "ui call hsBeginPage(0, 3)" in out and "ui call hsBeginPage(1, 3)" in out, out[-2000:]
    assert "ui select commenu stage 2 scloC" in out  # page 2, third button: Bird God
    assert "hsPager.pageText.text = 2 / 3" in out and "button1.textField.text = $TXCNA00912" in out, out[-600:]
    # Page 1 previews: mapflame frames follow the table rows (sligA is row 7), Rainbow first, Snowman 7th.
    assert "ui call setStageInfo(1, 15, 0, 24, 2, 7)" in out, out[-3000:]
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_comlevel", "--movie-advance", "30", "--movie-input",
                  "down,enter,wait:60,pagedown,wait:5,pagedown,wait:5,pagedown,wait:20", size="320x180")
    assert re.findall(r"^ui stage page (\d) / 3", out, re.M) == ["2", "3", "1"], out[-2000:]
    assert "setBtnInfo(5, $TXCNA00929" in out  # page 3 ends with Deep Sea (Beta), sseaQ (MenuNum 28)


def test_ui_stage_list_grid_matches_clone():
    # The stage list is a two-column grid, as in Happy Clone (2026-11-02): six Downs from Rainbow walk the left column
    # and turn the page at its bottom (Ketchup Avenue -> page 2, Forest: v3_stage_snowman.png before the fix showed
    # the clone there), Up at the top turns back to Ketchup Avenue (v3_stage_up.png), Right from Rainbow is Snowman.
    base = ("--ui", "flow", "--flow-scene", "vsc_comlevel", "--movie-advance", "30", "--movie-input")
    out, _ = shot(*base, "down,enter,wait:60,down,down,down,down,down,wait:10", size="320x180")
    assert "ui select commenu stage 5 " in out and "ui stage page" not in out, out[-1500:]  # Ketchup Avenue, page 1
    out, _ = shot(*base, "down,enter,wait:60,down,down,down,down,down,down,wait:10", size="320x180")
    assert "ui stage page 2 / 3" in out and re.findall(r"^ui select commenu stage (\d+) (\w+)", out, re.M)[-1][0] == "0",         out[-1500:]  # page 2, first button (Forest)
    out, _ = shot(*base, "down,enter,wait:60,down,down,down,down,down,down,wait:10,up,wait:10", size="320x180")
    assert re.findall(r"^ui stage page (\d) / 3", out, re.M) == ["2", "1"], out[-1500:]
    assert re.findall(r"^ui select commenu stage (\d+)", out, re.M)[-1] == "5", out[-1500:]  # back on Ketchup Avenue
    out, _ = shot(*base, "down,enter,wait:60,right,wait:10", size="320x180")
    assert re.findall(r"^ui select commenu stage (\d+) (\w+)", out, re.M)[-1] == ("6", "sligB"), out[-1500:]  # Snowman


def test_ui_skirmish_tutorial_prompt_matches_clone():
    # Single Player -> Skirmish Mode asks first (seen in Happy Clone, 2026-11-02; that frame's capture was overwritten
    # by the next one, so its geometry is checked against the clone's same-style dialog v2_dialog_mission.png): the
    # native dialog layer over the menu shows UI_dialog's MultiDialog with TXCDI00129 and Yes / No, Yes focused.
    # No -> the difficulty menu; Yes -> the Tutorial menu. Until the save profile records the tutorial as done.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "p.json"
        out, px = shot("--ui", "flow", "--flow-scene", "vsc_singlemode", "--save-file", save, "--movie-advance", "30",
                       "--movie-input", "down,wait:10,enter,wait:60", size="1280x720")
        assert "ui dialog $TXCDI00129" in out and "ui open comlevel" not in out, out[-1500:]
        orange = lambda p: p[0] > 170 and 50 < p[1] < 170 and p[2] < 90
        for pixels in (px, _clone_px("v2_dialog_mission.png")):  # centred frame, thin orange border
            xs = [x for x in range(150, 1130) if orange(pixels[300 * 1280 + x])]
            left, right = [x for x in xs if x < 450], [x for x in xs if x > 830]
            assert left and right and abs((left[0] + right[-1]) / 2 - 640) <= 4, (left, right)
            assert left[-1] - left[0] <= 3 and right[-1] - right[0] <= 3, (left, right)
        text = [p for y in range(250, 300) for x in range(320, 960) for p in [px[y * 1280 + x]] if min(p) > 220]
        assert len(text) > 1500, len(text)  # the two message lines
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_singlemode", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,wait:10,enter,wait:60,right,wait:10,enter,wait:60", size="320x180")
        assert "ui dialog closed: no" in out and "ui open comlevel (push)" in out, out[-1500:]
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_singlemode", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,wait:10,enter,wait:60,enter,wait:60", size="320x180")
        assert "ui dialog closed: yes" in out and "ui host screen vsc_tut (from singlemode)" in out, out[-1500:]
        save.write_text('{"version": 2, "items": [], "loadouts": {}, "settings": {"tutorialDone": 1}}', encoding="utf-8")
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_singlemode", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,wait:10,enter,wait:60", size="320x180")
        assert "ui dialog" not in out and "ui open comlevel (push)" in out, out[-1500:]


def test_hud_battle_start_banner():
    # scr_HUDOpenGameBattleStart queues HUD display event 4 (Codex 6E77D0 / BBB730: descriptor 6). Its banner is
    # INFERRED to be Overlay.bannerSet.StartSet (crossed swords, then "Go!"; campaign_start / coopStart match the
    # flag variants), its text lines empty (TXEVM00010 is not in the dictionaries). Its timeline: swords to "Go!"
    # (frame 41, held ~2 s), then Start_out (140) to a stop on 152, after which the overlay hides again.
    play = (DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0", "--test-match", "5",
            "--hud-event", "4")
    orange = lambda px: sum(1 for y in range(250, 470) for x in range(440, 840)
                            if px[y * 1280 + x][0] > 200 and 70 < px[y * 1280 + x][1] < 170 and px[y * 1280 + x][2] < 70)
    out, px = shot(*play, "--hud-frames", "150", size="1280x720")
    assert "hud event: code 4 -> display descriptor 6" in out and "hud: battle-start banner" in out, out[-1500:]
    assert orange(px) > 5000, orange(px)  # "Go!"
    out, px = shot(*play, "--hud-frames", "200", size="1280x720")
    assert "hud: battle-start banner done" in out and orange(px) == 0, (orange(px), out[-1500:])


def test_original_hud_in_match():
    # The original HUD (UI_NewHUD/HUD.sgfx) driven per Codex's docs/HUD_NATIVE_CONTRACT.md: HPGauge / MPGauge X scale =
    # raw current (cap 250), level text, EXP frame, damage trail, timer states (0 or >=60 normal, 10..59 red, 1..9
    # flash). Against Happy Clone (v3_match_06.png, Lv1 Warrior at full 80 HP): the HP fill is ~3.38 px per HP point
    # there; ours at 1280x720 must scale the same, and the HP/level frame outline must overlap the clone's.
    play = (DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0")
    out, px = shot(*play, "--test-match", "120", size="1280x720")
    assert "play: original HUD UI_NewHUD/HUD.sgfx" in out, out[-1500:]
    m = re.search(r"^hud: hp ([\d.]+)/80 trail ([\d.]+) ap 60/60 lv 1 exp 0 \(0\.00\) time 779 state 1 skills ", out, re.M)
    assert m, out[-800:]
    hp = float(m.group(1))
    green = [x for x in range(100, 520) if px[52 * 1280 + x][1] > 150 and px[52 * 1280 + x][2] < 90
             and px[52 * 1280 + x][0] < 220]
    assert green and hp > 5, (hp, green[:3])
    per_hp = (green[-1] - green[0] + 1) / hp
    assert abs(per_hp - 271 / 80) < 0.25, per_hp  # clone: 271 px for 80 HP
    clone = _clone_px("v3_match_06.png")
    dark = lambda pix: [max(pix[y * 1280 + x]) < 45 for y in range(10, 115) for x in range(30, 440)]
    assert _iou(dark(px), dark(clone)) > 0.25, _iou(dark(px), dark(clone))
    for t, state in (("845", 2), ("895", 3)):  # 55 s left -> red digits; 5 s left -> the flash state
        out, _ = shot(*play, "--test-match", t, size="320x180")
        assert re.search(rf"^hud: .* state {state} skills ", out, re.M), out[-600:]
    out, _ = shot(*play, "--test-match", "60", "--hud", "text", size="320x180")
    assert "original HUD" not in out and "hud:" not in out  # --hud text: ours


def test_skill_learning_matches_native_contract():
    # docs/NATIVE_UI_REQUESTS_1_5.md section 1: ordered learning (63D1C0: first unowned pattern skill whose category
    # A/B/team holds < 3), level + 1 initial attempts (692604..6926A7). Every class's pat000 at Lv1 and Lv5 must give
    # the contract's slots (work/codex/ui_followup/output/contract.json examples, checked natively by Codex).
    contract = json.loads((ROOT / "work/codex/ui_followup/output/contract.json").read_text(encoding="utf-8"))
    cats = {"A": 0, "B": 1, "T": 2}
    for ex in contract["skills"]["examples"]:
        for want in (ex["levels"][0], ex["levels"][4]):
            out, _ = shot(SLIGB, "--play", "--class", ex["class_name"], "--level", str(want["level"]), "--skill-pattern",
                          ex["pattern"], "--countdown", "0", "--test-match", "1", "--opponents", "0", size="160x120")
            got = [[], [], []]
            for kind, cat in re.findall(r"^skill learned: Player: .* \((\w+)\), category ([ABT]), Lvl", out, re.M):
                got[cats[cat]].append(kind)
            assert got == want["slots"], (ex["class_name"], want["level"], got, want["slots"])
    # A level-up in a match makes one more learning attempt (693C00): a levelling fighter learns one skill at Lvl2.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--allies", "3", "--test-match", "900",
                  "--test-match-log", "900", size="160x120")
    m = re.search(r"^level up: (\S+) Lvl2 ", out, re.M)
    assert m, out[-2000:]
    tail = out[m.start():]
    assert re.search(rf"^skill learned: {re.escape(m.group(1))}: .*, Lvl2$", tail, re.M), tail[:800]


def test_key_bindings_listed_and_named():
    # --list-bindings prints all 44 key fields with the effective key and its layer; --bind takes key names.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "p.json"
        r = run("--list-bindings", "--save-file", save)
        rows = [l.split() for l in r.stdout.splitlines() if l and not l.startswith(("language", "field"))]
        assert len(rows) == 44, r.stdout
        assert "mapMenu                  9      [ TAB ]      clone default" in r.stdout, r.stdout
        assert "skillA                   49     [ 1 ]        KeyboardCustomize.json" in r.stdout
        run("--bind", "gimmick=G", "--bind", "skillA=MOUSE3", "--save-file", save)
        r = run("--list-bindings", "--save-file", save)
        assert "gimmick                  71     [ G ]        saved" in r.stdout, r.stdout
        assert "skillA                   1024   [ MOUSE3 ]   saved" in r.stdout
        assert "camReset                 81     [ Q ]        saved" in r.stdout  # the clone defaults kept
        r = run("--bind", "shot=NOPE", "--save-file", save)
        assert "rejected: unknown key" in r.stdout and r.returncode == 1


def test_key_bindings_editable_and_persisted():
    # Bindings are editable and saved (KEYBOARD_NATIVE_CONTRACT.md requirement): compiled + table layers, then the
    # account layer from the profile ("bind.<field>"), Happy Clone's bindings when none are saved (user decision).
    # --bind changes one; --reset-bindings returns the account layer to the installed table values (map M, guard
    # SPACE). Gameplay input, Controls, key help and tokens all read this one map.
    tip = ("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "2", "--movie-string", "PXTIP00014")
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "p.json"
        out, _ = shot(*tip, "--save-file", save, size="160x90")
        assert "Press the [ TAB ] button" in out, out[-400:]  # no saved bindings: the clone's account layer
        r = run("--save-file", save, "--bind", "mapMenu=71")  # G
        assert r.returncode == 0 and "save: bind mapMenu = 71" in r.stdout, r.stdout
        out, _ = shot(*tip, "--save-file", save, size="160x90")
        assert "Press the [ G ] button" in out, out[-400:]
        saved = json.loads(save.read_text(encoding="utf-8"))["settings"]
        assert saved["bind.mapMenu"] == 71 and saved["bind.shot"] == 512, saved  # the rest of the clone layer kept
        r = run("--save-file", save, "--reset-bindings")
        assert r.returncode == 0 and "key bindings reset" in r.stdout, r.stdout
        out, _ = shot(*tip, "--save-file", save, "--movie-string", "PXTBA00242", size="160x90")
        assert "Press the [ M ] button" in out and "guarding with [ SPACE ]" in out, out[-600:]
        r = run("--save-file", save, "--bind", "noSuchKey=5")
        assert r.returncode == 1 and "rejected: no such binding field" in r.stdout, r.stdout


def test_ui_tutorial_screen_original():
    # The PC Tutorial screen (docs/NATIVE_UI_REQUESTS_1_5.md section 4): UI_menu/campaign.sgfx, root on c5 (the
    # `tutorial` clip), SceneStart("tutorial_mission"), setMissionSelectParam rows 1..3 (cam_TUTORIAL_01 lessons;
    # after the first, "$TXMCT00015" until cleared), refleshTutorialSelectScreen, setFocusTutorialButton. As the
    # clone shows it: "Tutorial", "The introduction to war" focused, two "???", Back, help "Learn the rules of war"
    # (the original sword-hilt buttons). A native-side controller owns input: Down focuses row 2 (locked: refused),
    # Up + Enter launches lesson 1 (CM:mission00.nut on sligB in the match child), Esc closes.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "p.json"
        base = ("--ui", "flow", "--flow-scene", "vsc_singlemode", "--save-file", save, "--movie-advance", "30",
                "--movie-input")
        out, px = shot(*base, "down,down,wait:10,enter,wait:60", "--movie-get", "host:_currentframe",
                       "--movie-get", "host:MenuName", size="1280x720")
        assert "ui host screen vsc_tut (from singlemode)" in out and "host:_currentframe = 6" in out, out[-1500:]
        assert "host:MenuName = tutorial_mission" in out and "host vsc_tut: as2 0 errors" in out, out[-1500:]
        for row in ("setMissionSelectParam(1, $TXCMT00001, $TXCMT00011", "setMissionSelectParam(2, $TXMCT00015",
                    "setMissionSelectParam(3, $TXMCT00015", "setFocusTutorialButton(1)"):
            assert "ui tutorial call " + row in out, (row, out[-2000:])
        # Labels: the focused row and the help line are white; the unfocused rows draw in the buttons' own grey "up"
        # state (shown since the VM runs subclass accessors with their super - Gemini/CLIK selected / focused
        # setters - as Flash does). No clone capture of this screen exists; light neutral text on every row.
        white = lambda y, x0=60, x1=520: sum(1 for x in range(x0, x1) for yy in range(y - 10, y + 10)
                                               if min(px[yy * 1280 + x]) > 140 and
                                               max(px[yy * 1280 + x]) - min(px[yy * 1280 + x]) < 40)
        for y in (152, 230, 306, 383, 601):  # four button labels and the help line
            assert white(y, 60, 900 if y == 601 else 520) > 40, (y, white(y))
        out, _ = shot(*base, "down,down,wait:10,enter,wait:60,down,wait:10,enter,wait:10,up,wait:10,enter,wait:10,"
                      "esc,wait:30", size="320x180")
        assert "ui tutorial focus 2" in out and "ui tutorial lesson 2 is locked" in out, out[-1500:]
        assert "ui launch tutorial mission00 (sligB)" in out and "--play-mission campaign/default/cam_TUTORIAL_01.bres" in out
        assert "ui host screen vsc_tut closed" in out and "ui host screen vsc_tut returned" in out, out[-1500:]


def test_hud_kill_log_matches_clone():
    # HUD.MessageLogSet.Text (docs/NATIVE_UI_REQUESTS_1_5.md section 2): defeats as TXHML00001 with names coloured by
    # the recovered rule (own name f0f020, own team 2dc6ff, other team ff5c5c), last five lines, as the clone's log
    # (v3_match_06: "Frank. has defeated Michiru.!" with blue / red names at the left, y ~ 215-320).
    with tempfile.TemporaryDirectory() as tmp:
        out, px = shot(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0", "--allies", "4", "--opponents", "5",
                       "--test-match", "300", size="1280x720")
    lines = re.findall(r"^log: (.*)$", out, re.M)
    defeats = [l for l in lines if "has defeated" in l]
    assert defeats, out[-1500:]
    assert re.fullmatch(r'<font color="#(2dc6ff|ff5c5c|f0f020)">[^<]+</font> has defeated '
                        r'<font color="#(2dc6ff|ff5c5c|f0f020)">[^<]+</font>!', defeats[-1]), defeats[-1]
    blue = sum(1 for y in range(205, 330) for x in range(40, 300)
               if px[y * 1280 + x][2] > 200 and px[y * 1280 + x][0] < 120 and px[y * 1280 + x][1] > 150)
    red = sum(1 for y in range(205, 330) for x in range(40, 300)
              if px[y * 1280 + x][0] > 220 and px[y * 1280 + x][1] < 130 and px[y * 1280 + x][2] < 130)
    assert blue > 50 and red > 50, (blue, red)


def test_hud_skill_panel_matches_clone():
    # HUD.SkillSet_mouse driven from the learned skills (docs/NATIVE_UI_REQUESTS_1_5.md section 1, HUD contract
    # C05250 / C016D0): rows by the native selector mapping (A -> skill3_* left, B -> skill2_*, team -> skill1_*
    # right), icon frames (Smash 2, Stone 6 verified; 1 = empty slot), the cursor on A1, cells on their steady frame.
    # Against the clone's Lv1 Warrior panel (v3_match_06): the Smash and Stone cells match pixel for pixel.
    from PIL import Image, ImageChops, ImageStat
    out, px = shot(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0",
                   "--test-match", "120", size="1280x720")
    assert re.search(r"hud: .* skills Smash#2\(1\.00\) \| Stone#6\(1\.00\) \|$", out, re.M), out[-1500:]
    ours = Image.new("RGB", (1280, 720))
    ours.putdata(px)
    clone = Image.open(CLONE / "v3_match_06.png").convert("RGB")
    diff = lambda x: sum(ImageStat.Stat(ImageChops.difference(ours.crop((x + 8, 638, x + 38, 668)),
                                                              clone.crop((x + 8, 638, x + 38, 668)))).mean) / 3
    assert diff(665) < 4 and diff(835) < 4, (diff(665), diff(835))  # A1 Smash (with the cursor), B1 Stone
    for x in (713, 761, 883, 931, 1000, 1048, 1096):  # empty slots: frame 1 over the scene (translucent)
        assert diff(x) < 30, (x, diff(x))


def test_select_screen_on_native_proxies():
    # Respawn / class select (docs/NATIVE_UI_REQUESTS_1_5.md section 5): UI_Select/Select.sgfx with _root.fromApp set
    # (the movie's debug sample mode off) and host methods on its Data.Core / State.Protocol.* proxy_ objects; started
    # with core.process(new State.ToFirstSortie(true)). The movie must take its data from the proxies (charas with our
    # names, the clock from gameTime), run its state machine to JobSet after the createModels callback, and move on
    # with input: Right -> Cleric (renderModel(1, 0)), Enter -> set page (setName), Enter -> tower page.
    out, px = shot("--ui", "movie", "--movie", "UI_Select.bres#Select.sgfx", "--select-screen", "first",
                   "--movie-advance", "90", size="1280x720")
    assert "degug = false" in out and "as2 0 errors" in out.replace("movie: as2 0 errors", "as2 0 errors"), out[-1500:]
    for line in ("select proxy Data.Core.getCharaNum() -> 5", "select proxy Data.Core.requestChara([object], [object], 4)",
                 "select callback Selected.createModels", "entry [State.Respown.Selected.JobSet.Job]",
                 "select proxy State.Protocol.Core.gameTime() -> 600"):
        assert line in out, (line, out[-2500:])
    assert "chara fields:" in out and " tag_=" in out  # the movie's own chara shape
    white = lambda x0, x1, y0, y1: sum(1 for y in range(y0, y1) for x in range(x0, x1) if min(px[y * 1280 + x]) > 215)
    assert white(120, 230, 85, 105) > 30 and white(120, 230, 117, 137) > 30  # "Player", "Ricardo." rows (friend list)
    assert white(990, 1080, 85, 105) > 30   # "Ryo." (enemy list)
    assert white(800, 890, 140, 160) > 30   # the clock "10:00"
    out, _ = shot("--ui", "movie", "--movie", "UI_Select.bres#Select.sgfx", "--select-screen", "first",
                  "--movie-advance", "90", "--movie-input", "right,wait:20,enter,wait:60,enter,wait:60", size="320x180")
    assert "select proxy State.Protocol.Selected.renderModel(1, 0, [object])" in out, out[-2000:]
    assert "select proxy State.Protocol.Selected.setName(1, 2)" in out, out[-2000:]
    assert "entry [State.Respown.Selected.JobSet.Set]" in out, out[-2000:]


def test_select_screen_tower_choice_is_the_respawn_point():
    # With an owned tower, the tower page offers it next to the castle; choosing it (Right, Enter) sends the
    # player out there: the toSortie tower tag and the respawn point are the same building.
    with tempfile.TemporaryDirectory() as tmp:
        r = run(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0", "--allies", "4",
                "--opponents", "4", "--own-tower", "3", "--test-select",
                "wait:330,right,wait:20,enter,wait:40,enter,wait:40,right,wait:20,enter,wait:40",
                "--size", "1280x720", "--screenshot", Path(tmp) / "end.bmp")
    out = r.stdout
    m = re.search(r"select sortie: toSortie job \d set \d tower (\w+)", out)
    assert m and m.group(1).startswith("gfmo"), out[-2000:]  # a tower, not the castle (gcmo*)
    assert re.search(rf"Player respawned at {m.group(1)} ", out), out[-2000:]


def test_select_screen_on_live_death_and_respawn():
    # The original respawn / class select in a match (docs/NATIVE_UI_REQUESTS_1_5.md section 5, live data): the
    # player dies, UI_Select opens over the match (State.ToRespown) with the live roster, clock and buildings; the
    # movie's own death countdown runs on respownTime, then class select (Right = Cleric types), set page (setName:
    # TXSTN20000 / TXSTN20001 "Cleric" / "Engineer"), tower page (the stage map via img://minimap_), Enter = sortie.
    # The game rebuilds the player as a cleric (level / scores kept) and respawns it at the chosen building.
    from PIL import Image
    with tempfile.TemporaryDirectory() as tmp:
        keys = ("wait:330,shot:class,right,wait:20,enter,wait:40,shot:set,enter,wait:40,shot:tower,right,wait:20,"
                "enter,wait:40")
        r = run(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0", "--allies", "4",
                "--opponents", "4", "--test-select", keys, "--size", "1280x720", "--screenshot", Path(tmp) / "end.bmp")
        out = r.stdout
        assert r.returncode == 0, out[-2000:] + r.stderr
        shots = {k: list(Image.open(Path(tmp) / f"{k}.bmp").convert("RGB").getdata()) for k in ("class", "set", "tower")}
    assert "select open (respawn)" in out, out[-2000:]
    assert re.search(r"select sortie: toSortie job 1 set 0 tower \w+", out), out[-2000:]
    assert "class change: Player warrior -> cleric (Lvl1)" in out and re.search(r"Player respawned at \w+", out), out[-2000:]
    assert "test-select: respawned after" in out
    # Class previews (renderModel): each class model rendered alone into a 512 px image, served as img://class_<cls>.
    for cls in ("warrior", "cleric"):
        m = re.search(rf"select preview {cls}: 512x512, (\d+) covered pixels", out)
        assert m and int(m.group(1)) > 10000, (cls, out[-1500:])
    assert re.search(r"^hud: hp 65/65 .* skills Healing#10", out, re.M), out[-1500:]  # cleric stats and icon (native frame)
    white = lambda px, x0, x1, y0, y1: sum(1 for y in range(y0, y1) for x in range(x0, x1) if min(px[y * 1280 + x]) > 215)
    assert white(shots["class"], 140, 260, 85, 105) > 30, "roster row (Player) missing"
    assert white(shots["class"], 820, 900, 140, 160) > 20, "live clock missing"
    assert white(shots["set"], 300, 560, 575, 600) > 40 or white(shots["set"], 200, 900, 560, 600) > 40
    # The tower page shows the stage map (pale snow-white island on the map panel) where the panel was dark before.
    pale = sum(1 for y in range(150, 520, 3) for x in range(420, 1240, 3)
               if min(shots["tower"][y * 1280 + x]) > 180)
    assert pale > 300, pale


def test_hud_key_help_prompt_and_game_set_banner():
    # Key help prompt (Overlay.keyhelp2, OBSERVED in Revival: "[ E ]" with "Open castle gate" centred, rv_s7.png):
    # TXHKH texts from the dictionary and the key bound to the action's input, so an edited binding shows its key.
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--yaw", "66.6", "--simulate", "2.5",
                   size="1280x720")
    assert "hud: key help [E] Open castle gate" in out, out[-1500:]
    rows = [y for y in range(280, 380) if sum(1 for x in range(560, 720) if min(px[y * 1280 + x]) > 220) >= 3]
    assert rows, "no centred prompt text"  # white text centred near the screen middle
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "p.json"
        run("--bind", "gimmick=G", "--save-file", save)
        out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--yaw", "66.6", "--simulate", "2.5",
                      "--save-file", save, size="160x90")
    assert "hud: key help [G] Open castle gate" in out, out[-1500:]
    # Game set: WonSet ("Your Team Won!!") plays first; the rebuilt result panel waits for it.
    out, px = shot(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--level", "5", "--test-siege", "castle",
                   size="640x360")
    assert "hud: game set banner WonSet" in out, out[-1500:]
    yellow = sum(1 for y in range(150, 220) for x in range(120, 520)
                 if px[y * 640 + x][0] > 200 and px[y * 640 + x][1] > 160 and px[y * 640 + x][2] < 80)
    assert yellow > 500, yellow


def test_hud_message_log_events():
    # HUD.MessageLogSet as the clone's log (v3_match_*: defeats, "Tower 1 has been built!", "Your allies are nearing
    # the enemy castle!", "X died from a suicidal act!"): Game::LogLines from the TXHML templates over a full match.
    out, _ = shot(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0", "--allies", "4",
                  "--opponents", "4", "--test-match", "900", "--test-match-log", "900", size="320x180")
    lines = re.findall(r"^log: (.*)$", out, re.M)
    want = [r'<font color="#(2dc6ff|ff5c5c|f0f020)">[^<]+</font> has defeated <font color="#(2dc6ff|ff5c5c|f0f020)">[^<]+</font>!',
            r"Tower \d has been built!",
            r"(Tower \d has been destroyed!|Tower \d is under attack!|The enemy approaches your castle!|"
            r"Your allies are nearing the enemy castle!|Attacking the enemy castle!|Your castle is under siege!)"]
    for w in want:
        assert any(re.fullmatch(w, l) for l in lines), (w, lines[-10:])
    assert "hud killlog: " in out
    # The time messages, deterministic without bots (the match runs its full 900 s; tower counts level).
    out, _ = shot(DATA / "stage/mini/sligB.bres", "--play", "--countdown", "0", "--allies", "0", "--opponents", "0",
                  "--test-match", "900", "--test-match-log", "900", size="160x90")
    lines = re.findall(r"^log: (.*)$", out, re.M)
    assert "5 minutes left!" in lines and "1 minute left! Head-to-head!" in lines, lines


def test_hud_learning_roulette():
    # A skill learned in the match spins its cell (C02120 state 1, data UI_common rouletteSlot_ / HUD_Common): the
    # slot "Warrior<category><column>" cycles its items' icons (native icon frames), then lands on the learned icon.
    from PIL import Image
    with tempfile.TemporaryDirectory() as tmp:
        r = run(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0", "--opponents", "0",
                "--test-levelup", "2", "--size", "1280x720", "--screenshot", Path(tmp) / "end.bmp")
        out = r.stdout
        mid = list(Image.open(Path(tmp) / "roulette_mid.bmp").convert("RGB").getdata())
        end = list(Image.open(Path(tmp) / "end.bmp").convert("RGB").getdata())
    assert r.returncode == 0, out[-1500:]
    rolls = re.findall(r"^hud roulette: (Warrior\d\d) cell (\d_\d), (\d+) items, ([\d.]+) s$", out, re.M)
    assert len(rolls) == 2, out[-1500:]
    assert rolls[0][:2] == ("Warrior01", "3_2") and rolls[1][:2] == ("Warrior11", "2_2"), rolls  # ChargeAttack, Roar
    assert all(0.58 <= float(t) <= 0.67 for *_, t in rolls)  # (35 + 0..5) / 60 s
    assert re.search(r"skills Smash#2\(1\.00\) ChargeAttack#4\(1\.00\) \| Stone#6\(1\.00\) Roar#7\(1\.00\) \|", out)
    cell = lambda px: [px[y * 1280 + x] for y in range(638, 668) for x in range(891, 921)]  # B2 (skill2_2) icon
    assert cell(mid) != cell(end)  # mid-roll shows another icon than the landed one


def test_item_level_bands_and_seeded_roll():
    # Codex HUD_GAPS_RECOVERY (A39070 / A3CC40, native_checks.py): the level delta over the 1-7 / 8-10 / 11-15 / 16-30 /
    # 31-50 bands (anchors min, LvUp_Max, MaxBreak_01..03; negative anchors inherit; rounded half away from zero) and
    # the xorshift-seeded base roll. Expected values are Codex's native-execution results.
    out = run("--test-item-formulas").stdout
    expected = {1: 0, 2: 10, 7: 60, 8: 75, 9: 90, 10: 105, 11: 115, 15: 155, 16: 165, 30: 305, 31: 315, 50: 505}
    for level, delta in expected.items():
        assert f"item-delta: {level} [100 205 255 405 605] -> {delta}\n" in out, (level, out)
    for case in ("31 [100 100 100 100 110] -> 1", "31 [100 100 100 100 90] -> -1", "50 [100 205 -1 -1 -1] -> 105",
                 "50 [100 205 255 -1 -1] -> 155", "7 [205 100 100 100 100] -> -60"):
        assert f"item-delta: {case}" in out, (case, out)
    for case in ("seed 0 level 1 -> 118", "seed 305419896 level 8 -> 183", "seed 98765 level 15 -> 257"):
        assert f"item-roll: {case}" in out, (case, out)


def test_tutorial_lesson1_completes():
    # Tutorial lesson 1 (cam_TUTORIAL_01 CM:mission00.nut) played by the TEST autopilot (--test-tutorial) runs to its
    # mission result: every scripted step and dialog (intro, camera, zoom, move, attack, Smash, stone, guard, skill
    # change, review, tower build, death trap, voice macro) and the battle until the script declares the mission clear.
    out, _ = shot(DATA / "stage/mini/sligB.bres", "--play", "--play-mission", "campaign/default/cam_TUTORIAL_01.bres",
                  "--opponents", "0", "--allies", "0", "--test-tutorial", "2000", size="160x90")
    for doc in ("T000_01", "T000_05", "T000_07", "T100_08", "T000_10", "T000_11", "T000_12", "T100_15"):
        assert f"dialog {doc} closed" in out, (doc, out[-1500:])
    for step in ("#TXTBA00011", "#TXTBA00021", "#TXTBA00042"):
        assert f"autopilot: step {step}" in out, step
    assert "mission: player profile PlayerWarrior (warrior, 4 items)" in out
    assert "mission: result clear" in out and re.search(r"autopilot: clear after [\d.]+ s", out), out[-1500:]


def test_tutorial_lesson2_completes():
    # Tutorial lesson 2 (CM:mission01.nut, the mage) on sdarA, played by the TEST autopilot: Fire Ball, Lightning
    # Strike, a self-enchant (Wind), enchanted melee, Wind Blast, enchanting Allan (bot 101), the max-charge shot,
    # then the last targets until the script declares success. Exercises the mage shot family by enchant
    # (RemoteRepeat shots costing PlayerSkillParam AP), cast-skill use reported at cast completion, and the
    # BEGIN_CASTING / MAX_CHAGE_SHOT messages.
    out, _ = shot(DATA / "stage/mini/sdarA.bres", "--play", "--play-mission",
                  "campaign/default/cam_TUTORIAL_01.bres#CM:mission01.nut", "--opponents", "0", "--allies", "0",
                  "--test-tutorial", "1200", size="160x90")
    assert "mission: player profile PlayerMage (mage, 3 items)" in out, out[-1500:]
    for marker in ("script> successshot()", "script> useth()", "script> ss2()", "script> endE()", "script> maxS()"):
        assert marker in out, (marker, out[-1500:])
    assert "enchant: Player gives Allan enc_wind_attack" in out
    assert "mission: result success" in out and re.search(r"autopilot: success after [\d.]+ s", out), out[-1500:]


def test_tutorial_lesson3_completes():
    # Tutorial lesson 3 (CM:mission02.nut, the cleric) on sligB, TEST autopilot, to the script's success: two heals
    # on the injured allies (scr_GetRecordTotalHealCount), the ballista step (build, mount, three kills by gimmick),
    # Transport to the front tower, a ladder up the enemy wall, the drop into the castle (trap 1004), the battering
    # ram breaking the Black gate and the castle monument (MESSAGE_GAME_BREAK_BLACK_CASTLE_MONUMENT).
    out, _ = shot(SLIGB, "--play", "--play-mission", "campaign/default/cam_TUTORIAL_01.bres#CM:mission02.nut",
                  "--opponents", "0", "--allies", "0", "--test-tutorial", "1200", size="160x90")
    assert "mission: player profile PlayerCleric (cleric, 4 items)" in out, out[-1500:]
    assert "heal: Player heals Allan" in out and "heal: Player heals Mighty" in out, out[-1500:]
    assert out.count("script> kill2099996()") >= 3 and "mission: dialog C002_05" in out, out[-1500:]
    assert "transport: Player takes" in out and "script> in1502()" in out, out[-1500:]
    assert re.search(r"built Ladder \S+ by Player", out) and "script> in1004()" in out, out[-1500:]
    assert "Black gate broken by Player" in out and "script> breakgate()" in out, out[-1500:]
    assert "mission: result success" in out and re.search(r"autopilot: success after [\d.]+ s", out), out[-1500:]


def test_ui_menu_backdrop():
    # UI_menu_bg.bres#menu_bg.sgfx draws behind the flow (scene 0, lightA: the clone's castle-gate scene). Its DDS
    # files are larger than the declared images, so bitmap fills scale by declared/stored size (else 1.6x zoom).
    out, px = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "60", size="1280x720")
    assert "menu backdrop: UI_menu_bg scene 0 (lightA)" in out, out[:1500]
    sky = [px[y * 1280 + x] for y in range(20, 60) for x in range(1150, 1270)]  # blue sky top right
    assert sum(1 for p in sky if p[2] > 180 and p[2] > p[0] + 40) > len(sky) * 0.6
    grass = [px[y * 1280 + x] for y in range(600, 640) for x in range(700, 1200)]  # field in front of the gate
    assert sum(1 for p in grass if p[1] > p[0] + 20 and p[1] > p[2] + 20) > len(grass) * 0.6
    out, px2 = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--menu-bg", "-1", "--movie-advance", "60",
                    size="1280x720")
    assert "menu backdrop" not in out and sum(1 for i in range(0, len(px), 97) if px[i] != px2[i]) > 1000


def test_ui_clone_profile_keyhelp_adjust():
    # Happy Clone comparison profile: a MEASURED APPROXIMATION (+48 movie units at 1280x720), not recovered behaviour.
    # Baseline unchanged; the shift is applied through the parent transform (keyhelp _xscale 101.5625 -> 47.26 local
    # units), re-derived from the unadjusted position each frame (no accumulation), and its row matches the clone's
    # c_main2.png row within 6 px (clone: 724..1144).
    def keyhelp_x(*extra, frames="60"):
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", frames, *extra, "--movie-get",
                      "menu.keyhelp.keyHelp._x", size="320x180")
        return float(re.search(r"menu\.keyhelp\.keyHelp\._x = ([-\d.]+)", out).group(1)), out
    base, out = keyhelp_x()
    assert "key-help adjust" not in out
    adj, out = keyhelp_x("--profile", "clone")
    assert "key-help adjust: +48 movie units (profile clone; measured approximation, not recovered)" in out, out[-800:]
    assert abs((adj - base) * 1.015625 - 48) < 0.01, (base, adj)
    assert keyhelp_x("--profile", "clone", frames="300")[0] == adj  # stable over time
    assert abs(keyhelp_x("--keyhelp-adjust", "10")[0] - base - 10 / 1.015625) < 0.01
    _, px = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "60", "--profile", "clone",
                 size="1280x720")
    xs = [x for x in range(560, 1280) if sum(1 for y in range(652, 676) if min(px[y * 1280 + x]) > 185) >= 2]
    assert abs(min(xs) - 724) <= 6 and abs(max(xs) - 1144) <= 6, (min(xs), max(xs))


def test_ui_flow_uses_native_controller_contract():
    # MenuFlow and MenuController share one routing / movie-call contract: setup, button, help and notice calls go
    # through the recovered native wrappers (exact value types and side calls); other calls use the same movie object
    # and log format; SceneModeState is polled every frame.
    fixture = ROOT / "src/tests/fixtures/menu_content_2026-11-01.json"
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--menu-content", fixture, "--movie-advance", "30",
                  size="320x180")
    # 0xDBC550: second value is a Number (buttons > 0), then setListTitleString("", "", "") for list type -1.
    # dispNews is on here because the fixture supplies news text for this menu (hasNews_).
    assert "ui call setupMenu(-1, 1, true, true, false, true, false, false, false)\n" in out, out[-2500:]
    assert out.index("ui call setupMenu(") < out.index("ui call setListTitleString(, , )") < out.index("setTitleString(")
    # 0xDBEA20 then 0xDBE5B0: setNoticeString, setKanbanSw(1), setKanban2Sw(0) for type 0 (native order).
    assert ("ui call setNoticePictNum(-1)\nui call setNoticeString(Local test notice, 0)\nui call setKanbanSw(1)\n"
            "ui call setKanban2Sw(0)\nui call dispKanban(true)") in out, out[-2500:]
    assert "ui scene mode state: not sentinel" in out and "ui call setHelpString(" not in out  # mainWif: no help
    out, _ = shot("--ui", "flow", "--movie-advance", "10", size="320x180")
    assert "ui call setTitleButtonName($TXMTI00001)\nui call setupTitle()" in out, out[-1500:]


def test_ui_local_menu_content():
    # Service-populated panels stay hidden offline; a local, dated fixture (not live content) exercises the movie's own
    # news ticker (setNewsString) and signboard (dispKanban / setKanbanSw + text fields).
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "30", size="320x180")
    assert "setNewsString" not in out and "dispKanban" not in out
    fixture = ROOT / "src/tests/fixtures/menu_content_2026-11-01.json"
    out, px = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--menu-content", fixture, "--movie-advance", "90",
                   "--movie-get", "menu.kanban.notice_set.textfield.text", size="1280x720")
    assert "offline fixture, not live content" in out and "ui call dispKanban(true)" in out, out[-1500:]
    assert "ui call setNewsString(Local test news: offline build, no live service connected., 20)" in out
    assert "ui call setNoticeString(Local test notice, 0)" in out and "notice_set.textfield.text = Local test notice" in out
    panel = [px[y * 1280 + x] for y in range(380, 560) for x in range(640, 1100)]  # signboard's white body
    assert sum(1 for p in panel if min(p) > 235) > len(panel) * 0.6
    with tempfile.TemporaryDirectory() as tmp:  # type 1: the alternate kanban2 panel carries the text
        f = Path(tmp) / "content.json"
        f.write_text('{"snapshot": "type-1 check", "kanban": {"text": "Notice type 1", "type": 1}}', encoding="utf-8")
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--menu-content", f, "--movie-advance", "90",
                      "--movie-get", "menu.kanban.notice_set.kanban2._visible", "--movie-get",
                      "menu.kanban.notice_set.kanban2.textfield.text", size="320x180")
    assert "kanban2._visible = true" in out and "kanban2.textfield.text = Notice type 1" in out, out[-600:]


def test_save_profile_loadout_changes_model_and_stats():
    # Offline save profile (Dress-Up's data): items are granted and equipped through the game's own checks (class
    # flag, slot type, ownership, shipped model) and a later process's match uses the loadout for the model parts and
    # the item stats. Without a loadout the starting set (ItemSetting EquipmentSet01) is used.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        r = run("--save-file", save, "--class", "warrior", "--equip", "weapon=ITEM_WEPON_0070")
        assert r.returncode == 1 and "rejected: not owned (inventory)" in r.stdout, r.stdout
        r = run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070", "--grant", "ITEM_HEAD_0170",
                "--grant", "ITEM_HEAD_0070", "--grant", "ITEM_WEPON_1560", "--equip", "weapon=ITEM_WEPON_0070",
                "--equip", "head=ITEM_HEAD_0170", "--equip", "head=ITEM_HEAD_0070", "--equip", "weapon=ITEM_WEPON_1560",
                "--equip", "body=ITEM_HEAD_0170")
        assert "warrior weapon=ITEM_WEPON_0070 equipped" in r.stdout and "head=ITEM_HEAD_0170 equipped" in r.stdout
        assert "head=ITEM_HEAD_0070 rejected: model dmet101 is not in Data/character" in r.stdout  # absent DLC part
        assert "weapon=ITEM_WEPON_1560 rejected: not equipable by warrior (WarriorEquip)" in r.stdout
        assert "body=ITEM_HEAD_0170 rejected: item type HELMET does not fit slot body" in r.stdout, r.stdout
        saved = json.loads(save.read_text(encoding="utf-8"))
        assert catalog_loadout(saved, "warrior") == {"weapon": "ITEM_WEPON_0070", "head": "ITEM_HEAD_0170"}, saved
        play = (DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0", "--test-match", "1")
        out, _ = shot(*play, "--save-file", save, size="160x120")
        assert "play: loadout weapon=ITEM_WEPON_0070 (Sword of Darkness)" in out, out[-1500:]
        assert "Player items: attack +318," in out and "head cmet001" in out and "weapon cwea001" in out, out[-1500:]
        out, _ = shot(*play, "--save-file", Path(tmp) / "absent.json", size="160x120")
        assert "Player items: attack +50," in out and "head cmet011" in out and "weapon cwea000" in out, out[-1500:]


def catalog_loadout(saved, cls):
    """A version-2 save's loadout for `cls` as slot -> catalog id (loadouts name owned-instance uids)."""
    assert saved["version"] == 2, saved
    by_uid = {it["uid"]: it["id"] for it in saved["items"]}
    return {slot: by_uid[uid] for slot, uid in saved["loadouts"].get(cls, {}).items()}


def test_save_profile_owned_instances_and_v1_migration():
    # Version 2 keeps owned item instances (uid, catalog id, level, exp, limitBreak) apart from the catalog, so two
    # copies of one sword are distinct and loadouts name instances. A version-1 save (catalog id -> level, loadouts by
    # catalog id) migrates: one instance per item, loadouts re-pointed, settings kept, the old file kept as .v1.bak.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        v1 = ('{"version": 1, "inventory": {"ITEM_WEPON_0070": 3, "ITEM_HEAD_0170": 1}, "loadouts": {"warrior": '
              '{"weapon": "ITEM_WEPON_0070", "head": "ITEM_HEAD_0170", "shield": "ITEM_SHIELD_9999"}}, '
              '"settings": {"BGMVolume": 7}}')
        save.write_text(v1, encoding="utf-8")
        r = run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070:5")
        assert r.returncode == 0, r.stdout
        assert "save: migrated v1 profile: 2 items -> instances, 2 loadout slots kept" in r.stdout, r.stdout
        assert "save: v1 warrior shield=ITEM_SHIELD_9999 is not owned; slot cleared" in r.stdout, r.stdout
        assert (Path(tmp) / "profile.json.v1.bak").read_text(encoding="utf-8") == v1
        saved = json.loads(save.read_text(encoding="utf-8"))
        swords = [it for it in saved["items"] if it["id"] == "ITEM_WEPON_0070"]
        assert sorted(it["level"] for it in swords) == [3, 5], saved  # two distinct copies
        assert len({it["uid"] for it in saved["items"]}) == len(saved["items"]) == 3, saved
        old = next(it["uid"] for it in swords if it["level"] == 3)
        new = next(it["uid"] for it in swords if it["level"] == 5)
        assert saved["loadouts"]["warrior"]["weapon"] == old, saved  # migrated loadout kept on the migrated copy
        assert catalog_loadout(saved, "warrior") == {"weapon": "ITEM_WEPON_0070", "head": "ITEM_HEAD_0170"}
        assert saved["settings"]["BGMVolume"] == 7 and saved["nextUid"] == 4, saved

        # Equip one specific copy by instance; a stale instance id is rejected and changes nothing.
        r = run("--save-file", save, "--class", "warrior", "--equip", f"weapon={new}")
        assert r.returncode == 0 and f"weapon={new} equipped (instance {new}, ITEM_WEPON_0070 level 5)" in r.stdout, r.stdout
        r = run("--save-file", save, "--class", "warrior", "--equip", "weapon=u999")
        assert r.returncode == 1 and "rejected: no such owned instance (stale handle)" in r.stdout, r.stdout
        saved = json.loads(save.read_text(encoding="utf-8"))
        assert saved["loadouts"]["warrior"]["weapon"] == new, saved
        out, _ = shot(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0",
                      "--test-match", "1", "--save-file", save, size="160x120")
        assert "play: loadout weapon=ITEM_WEPON_0070 (Sword of Darkness)" in out and "weapon cwea001" in out, out[-1500:]

        # A loadout naming an instance that is gone (edited file) clears that slot; uids are never reused.
        saved["items"] = [it for it in saved["items"] if it["uid"] != new]
        save.write_text(json.dumps(saved), encoding="utf-8")
        r = run("--save-file", save, "--class", "warrior", "--grant", "ITEM_HEAD_0170")
        assert f"save: warrior weapon names missing instance {new}; slot cleared" in r.stdout, r.stdout
        assert "as u4, level 1" in r.stdout, r.stdout
        saved = json.loads(save.read_text(encoding="utf-8"))
        assert "weapon" not in saved["loadouts"]["warrior"] and saved["nextUid"] == 5, saved

        # A newer version than this build is refused and left untouched.
        newer = '{"version": 3, "items": []}'
        save.write_text(newer, encoding="utf-8")
        r = run("--save-file", save, "--class", "warrior", "--grant", "ITEM_HEAD_0170")
        assert r.returncode == 1 and "is newer than this build (2)" in r.stdout, r.stdout
        assert save.read_text(encoding="utf-8") == newer


def test_ui_dressup_inventory_movie_from_flow():
    # Play -> Dress-Up & Power-Up (vsc_cus) opens the original UI_Item_Equipment movie as a host screen. Its own tab
    # clips call the recovered root callback getTabInfo, answered from the save profile via addItemTab
    # (docs/DRESSUP_NATIVE_CONTRACT.md). Grid input, thumbnails, stats panel and mannequin are not wired yet.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070", "--grant", "ITEM_HEAD_0170")
        out, px = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                       "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:90", size="1280x720")
    assert "ui host screen vsc_cus (from gamePlay)" in out and "as2 trace: from WINDOWS" in out, out[-2500:]
    assert "dressup: started warrior (jobStyle 0, profileIndex 0, set 0)" in out
    for tab, n in (("rightHand", 3), ("leftHand", 2), ("body", 1), ("head", 2), ("accessory", 0)):
        assert f"dressup: tab {tab}: {n} items, 5 rows" in out, (tab, out[-2500:])
    assert "as2 0 errors" in out
    title = [px[y * 1280 + x] for y in range(50, 80) for x in range(70, 300)]  # "Class & Equipment" (orange)
    assert sum(1 for p in title if p[0] > 220 and 120 < p[1] < 190 and p[2] < 60) > 150
    # Real input on the original grid: component parameters (PlaceObject clip actions) register the part tabs, the
    # Scaleform focus loop (numFocusGroups x numControllers) focuses the list, slotMaxNum sizes the element pool and
    # Rectangle.top/left index the rows. Right, right, confirm equips the third weapon (Sword of Darkness).
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070", "--grant", "ITEM_HEAD_0170")
        out, px = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                       "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120,right,right,wait:10,"
                       "enter,wait:30", "--movie-get", "host:inventory.tabList.itemTab", size="1280x720")
    assert "input: right down -> focus inventory.tabList.list (host vsc_cus)" in out, out[-2500:]
    assert "dressup: equipItem weapon=ITEM_WEPON_0070 (Sword of Darkness), unsaved" in out, out[-2500:]
    assert "host:inventory.tabList.itemTab = [Gemini.ItemEquipment.ItemTab rightHand]" in out
    counter = [px[y * 1280 + x] for y in range(236, 256) for x in range(555, 650)]  # "20 / 1024", not "undefined"
    assert sum(1 for p in counter if min(p) > 200) > 60


def test_graph_routing_both_teams_towers_gates():
    # Bot objective routes use the stage route graph path000.spd (RECOVERED search rules: XZ A*, edge value = direction,
    # team tags; work/claude/extract_20261110/FINDINGS.md 14c). Both teams reach every tower and the enemy gate.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--route-report", size="160x90")
    assert "play: route graph 431 nodes, 1002 edges (path000.spd)" in out, out[-1500:]
    routes = dict(re.findall(r"route (\w+ \w+ -> [\w ]+): (\d+) nodes", out))
    for team, castle, gate in (("White", "gcmoB_001", "gate Black"), ("Black", "gcmoA_001", "gate White")):
        for goal in ("gfmo_001", "gfmo_002", "gfmo_003", gate):
            assert int(routes.get(f"{team} {castle} -> {goal}", 0)) > 2, (team, goal, routes)
    # In play, bots take graph routes to their objectives (and fall back to the navmesh only when stuck / unreachable).
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--allies", "2", "--opponents", "2", "--simulate", "40",
                  size="160x90")
    graph = re.findall(r"bot route: \S+ \((White|Black)\) to (build tower \d|gate): graph", out)
    assert {t for t, _ in graph} == {"White", "Black"} and {g for _, g in graph} >= {"gate"}, out[-2000:]
    assert any(g.startswith("build tower") for _, g in graph), graph


def test_graph_edit_changes_bot_route_via_overlay():
    # Export sligB, close route node 137 (team tag -1: blocked for both teams, 437AA0) in graphs/path000.spd.json,
    # import as a data overlay: White's route to tower 2 and to the Black gate must avoid node 137 (Data untouched).
    tool = ROOT / "src/tools/asset_pipeline.py"
    pipe = lambda *a: subprocess.run([sys.executable, str(tool), *map(str, a)], capture_output=True, text=True,
                                     errors="replace", timeout=900)
    before, _ = shot(SLIGB, "--play", "--countdown", "0", "--route-report", size="160x90")
    base = re.search(r"route White gcmoB_001 -> gfmo_002: \d+ nodes, \d+ units \[([\d,]+)\]", before)
    assert base and "137" in base.group(1).split(","), before[-1500:]
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        r = pipe("export", "stage/mini/sligB.bres", tmp / "stage")
        assert r.returncode == 0, r.stdout + r.stderr
        gp = tmp / "stage" / "graphs" / "path000.spd.json"
        g = json.loads(gp.read_text(encoding="utf-8"))
        g["nodes"][137]["tag"] = -1
        gp.write_text(json.dumps(g), encoding="utf-8")
        r = pipe("import", tmp / "stage", tmp / "overlay")
        assert r.returncode == 0, r.stdout + r.stderr
        after, _ = shot(SLIGB, "--play", "--countdown", "0", "--route-report", "--data-overlay", tmp / "overlay",
                        size="160x90")
        # in play: a White bot's objective route to the Black gate now bypasses node 137
        play, _ = shot(SLIGB, "--play", "--countdown", "0", "--allies", "2", "--opponents", "0", "--simulate", "20",
                       "--data-overlay", tmp / "overlay", size="160x90")
    plain, _ = shot(SLIGB, "--play", "--countdown", "0", "--allies", "2", "--opponents", "0", "--simulate", "20",
                    size="160x90")
    route_of = lambda o: re.search(r"bot route: \S+ \(White\) to gate: graph, \d+ waypoints \[([\d,]+)\]", o)
    p0, p1 = route_of(plain), route_of(play)
    assert p0 and p1 and "137" in p0.group(1).split(",") and "137" not in p1.group(1).split(","), \
        (plain[-800:], play[-800:])
    edited = re.search(r"route White gcmoB_001 -> gfmo_002: \d+ nodes, \d+ units \[([\d,]+)\]", after)
    assert edited and "137" not in edited.group(1).split(",") and edited.group(1) != base.group(1), after[-1500:]
    gate = re.search(r"route White gcmoB_001 -> gate Black: \d+ nodes, \d+ units \[([\d,]+|unreachable)\]", after)
    assert gate and "137" not in gate.group(1).split(","), after[-1500:]


def test_rewards_once_per_match_persist_and_equip():
    # Local post-match rewards (src/runtime/rewards.h; REBUILD POLICY: Revival's awards come from its service). A
    # completed match's result carries a match id; the result screen grants the policy's items into the offline save
    # once: a second visit to the same result grants nothing, the item survives a restart, can be equipped and is worn
    # in the next match. A cancelled match writes no result, so nothing is claimed.
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        save, res = tmp / "profile.json", tmp / "result.json"
        r = run(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--allies", "0", "--test-match", "900",
                "--result-file", res, "--size", "160x90", "--screenshot", tmp / "m.bmp")
        assert r.returncode == 0 and res.exists(), r.stdout[-1000:]
        result = json.loads(res.read_text())
        assert result["completed"] is True and result["matchId"].startswith("sligB-"), result
        view = lambda: run("--ui", "result", "--result-file", res, "--save-file", save, "--movie-advance", "30",
                           "--size", "320x180", "--screenshot", tmp / "r.bmp").stdout
        first = view()
        earned = re.search(r"reward: earned (ITEM_\w+) \(([^)]*)\) as (u\d+), level 1 \[draw; rebuild policy\]", first)
        assert earned and "reward: draw, 1 item(s) by built-in default" in first, first[-1500:]
        item, uid = earned.group(1), earned.group(3)
        again = view()  # repeat visit to Results
        assert "reward: earned" not in again and f"reward: match {result['matchId']} already rewarded" in again, again[-800:]
        prof = json.loads(save.read_text())
        assert prof["claimedMatches"] == [result["matchId"]] and [x["uid"] for x in prof["rewards"]] == [uid], prof
        assert any(x["uid"] == uid and x["id"] == item for x in prof["items"]), prof["items"]
        # restart (new processes): equip the earned instance, then the next match wears it
        slot = "head" if "HEAD" in item else "weapon"
        r = run("--save-file", save, "--class", "warrior", "--equip", f"{slot}={uid}")
        assert f"warrior {slot}={uid} equipped (instance {uid}, {item} level 1)" in r.stdout, r.stdout
        r = run(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--allies", "0", "--save-file", save,
                "--class", "warrior", "--simulate", "1", "--size", "160x90", "--screenshot", tmp / "n.bmp")
        assert f"play: loadout {slot}={item}" in r.stdout, r.stdout[-1500:]
        # cancelled match: ends before a result -> no result file -> nothing to claim
        cancel = tmp / "cancel.json"
        r = run(SLIGB, "--play", "--countdown", "0", "--simulate", "2", "--result-file", cancel, "--size", "160x90",
                "--screenshot", tmp / "c.bmp")
        assert r.returncode == 0 and not cancel.exists(), r.stdout[-800:]
        # configurable policy: two copies of one sword for a draw
        policy = tmp / "policy.json"
        policy.write_text(json.dumps({"count": {"win": 0, "draw": 2, "loss": 0}, "pool": ["ITEM_WEPON_0070"]}))
        r = run(SLIGB, "--play", "--countdown", "0", "--opponents", "0", "--allies", "0", "--test-match", "900",
                "--result-file", res, "--size", "160x90", "--screenshot", tmp / "m2.bmp")
        out = run("--ui", "result", "--result-file", res, "--save-file", save, "--reward-policy", policy,
                  "--movie-advance", "30", "--size", "320x180", "--screenshot", tmp / "r2.bmp").stdout
        assert len(re.findall(r"reward: earned ITEM_WEPON_0070 ", out)) == 2, out[-1000:]
        assert len(json.loads(save.read_text())["claimedMatches"]) == 2


def test_flow_earned_item_dressup_equip_next_match():
    # Milestone loop on original screens: title -> skirmish on sseaB -> match -> result screen claims the local reward
    # (policy: one Sword of Darkness per match, REBUILD POLICY) into the save -> stage list; restart: Dress-Up equips the
    # earned instance with real input and saves; the next match wears it.
    with tempfile.TemporaryDirectory(dir=ROOT / "work") as tmp:
        tmp = Path(tmp)
        rel = tmp.relative_to(ROOT).as_posix()
        save, policy = tmp / "profile.json", tmp / "policy.json"
        policy.write_text(json.dumps({"count": {"win": 1, "draw": 1, "loss": 1}, "pool": ["ITEM_WEPON_0070"]}))
        keys = ("wait:45,enter,wait:90,enter,wait:60,down,wait:10,enter,wait:60,down,wait:10,enter,wait:60,right,"
                "wait:10,enter,wait:60,down,wait:10,enter,wait:60,down,wait:10,down,wait:10,right,wait:10,enter")
        r = subprocess.run([str(EXE), "--ui", "flow", "--size", "640x360", "--save-file", str(save), "--reward-policy",
                            str(policy), "--movie-input", keys, "--flow-match-args",
                            f"--countdown 0 --test-match 900 --size 160x120 --screenshot {rel}/match.bmp",
                            "--flow-result-args", f"--movie-advance 150 --movie-input enter,wait:5 --size 640x360 "
                            f"--screenshot {rel}/result.bmp", "--flow-return-shot", f"{rel}/return.bmp"],
                           capture_output=True, text=True, timeout=900, cwd=ROOT)
        out = r.stdout
        assert r.returncode == 0 and "ui launch skirmish sseaB" in out, out[-1500:]
        m = re.search(r"reward: earned ITEM_WEPON_0070 \(Sword of Darkness\) as (u\d+), level 1", out)
        assert m and "reward: saved " in out and "ui back to commenu" in out, out[-1500:]
        uid = m.group(1)
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120,right,right,wait:10,"
                      "enter,wait:30,esc,wait:40,enter,wait:150", size="640x360")
        assert f"dressup: equipItem weapon=ITEM_WEPON_0070 (Sword of Darkness), unsaved, instance {uid}" in out, out[-2500:]
        assert "dressup: saved " in out and "dressup: close" in out, out[-2500:]
        out, _ = shot(DATA / "stage/mini/sseaB.bres", "--play", "--class", "warrior", "--countdown", "0",
                      "--test-match", "1", "--save-file", save, size="160x120")
        assert "play: loadout weapon=ITEM_WEPON_0070 (Sword of Darkness)" in out, out[-1500:]


def test_graph_team_tags_and_unreachable_fallback():
    # Team tags (437AA0): every edge tagged -3 (closed to team 1 = White) -> White has no graph route (reported
    # unreachable) and its bots fall back to navmesh paths; Black still routes on the graph.
    tool = ROOT / "src/tools/asset_pipeline.py"
    pipe = lambda *a: subprocess.run([sys.executable, str(tool), *map(str, a)], capture_output=True, text=True,
                                     errors="replace", timeout=900)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        assert pipe("export", "stage/mini/sligB.bres", tmp / "stage").returncode == 0
        gp = tmp / "stage" / "graphs" / "path000.spd.json"
        g = json.loads(gp.read_text(encoding="utf-8"))
        for e in g["edges"]:
            e["tag"] = -3
        gp.write_text(json.dumps(g), encoding="utf-8")
        assert pipe("import", tmp / "stage", tmp / "overlay").returncode == 0
        rep, _ = shot(SLIGB, "--play", "--countdown", "0", "--route-report", "--data-overlay", tmp / "overlay",
                      size="160x90")
        play, _ = shot(SLIGB, "--play", "--countdown", "0", "--allies", "2", "--opponents", "2", "--simulate", "15",
                       "--data-overlay", tmp / "overlay", size="160x90")
    assert re.search(r"route White gcmoB_001 -> gate Black: 0 nodes, 0 units \[unreachable\]", rep), rep[-1500:]
    assert re.search(r"route Black gcmoA_001 -> gate White: \d{2} nodes", rep), rep[-1500:]
    assert re.search(r"bot route: \S+ \(White\) to \S+.*: navmesh", play), play[-2000:]
    assert re.search(r"bot route: \S+ \(Black\) to \S+.*: graph", play), play[-2000:]
    assert not re.search(r"bot route: \S+ \(White\) to \S+.*: graph", play), play[-2000:]


def test_skirmish_bots_mixed_classes_and_early_towers():
    # Revival comparison (work/claude/goal/clone/v3_match_start.png, Snowman skirmish 15 v 15, client 16b942d1,
    # LauncherDll 2ac67f24 with default [Fps60]): the roster mixes sword / staff / rod bots, and at 0:21 each team holds
    # its near tower (1 Black-side, 3 White-side) with both groups moving on tower 2. --bot-class profiles draws bot
    # classes from BotSetting botProfiles_ (WARRIOR / CLERIC / MAGE x6; draw INFERRED); the menu flow uses it.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--allies", "14", "--opponents", "15", "--bot-class", "profiles",
                  "--test-match", "25", "--test-match-log", "5", size="160x90")
    classes = set(re.findall(r"play: (?:White|Black) (warrior|cleric|mage) \(", out))
    assert classes == {"warrior", "cleric", "mage"}, classes
    upto = out[:out.index("test-match t=25")] if "test-match t=25" in out else out
    assert "tower 3 is now White" in upto and "tower 1 is now Black" in upto, out[-2500:]


def test_asset_pipeline_edits_every_family_in_game():
    # Priority 6: src/tools/asset_pipeline.py export -> edit -> import -> verify, then the runtime with
    # --data-overlay reads the edited files (Data untouched). Our BFBR encoder's output must pass the runtime's own
    # C++ decoder. One edit per resource family, each checked by its in-game effect:
    #   JSON (BFBR file)          PlayerSkillParam Smash costAP_ 35 -> 12      skill: ... AP -12
    #   text (.lng in BRES)       "has defeated" -> "has DEFEATED"            the kill log line
    #   texture (.dds DXT1/DXT5)  every colour block magenta (sligB.bres)     the rendered stage is magenta
    #   script (.nut in BRES)     stage_setting: gfmo_001 -> POWER_COLOR_WHITE the select screen can sortie there
    #   movie (.sgfx, CFX in BRES) an AS2 string (expanded to GFX for editing) the movie's trace prints it
    #   model (.rrm -> .obj)      the sky's vertices +500 in y               the loaded model's bounds move
    #   collision (.ccp -> .obj)  the stage floor +300 (CCB box recomputed)  --probe-ground reads the new floor
    #   navmesh (.spd navm -> .obj) the bots' mesh +250                    --probe-ground reports the nav floor
    #   audio (.xwb PCM -> .wav)  a wave at half volume, twice as long        --export-wave decodes the edit
    #   audio (.xwb ADPCM -> .wav) a music track at half volume, re-encoded   --export-wave: rms halves, loop kept
    #   animation (.rra -> .json) the root (Hips) translation keys +60       the posed character renders higher
    #   effect (.gfx -> .json)    a texture path renamed (same length)       --gfx-check reports the new name
    #   gimmick path (.gpt -> .json) raft path 01 +1000 in x, one point dropped  the raft starts 1000 further east
    #   UV animation (.rrt -> .json) a waterfall's V keys doubled            its texture offset after 10 s doubles
    tool = ROOT / "src/tools/asset_pipeline.py"
    pipe = lambda *a: subprocess.run([sys.executable, str(tool), *map(str, a)], capture_output=True, text=True,
                                     errors="replace", timeout=900)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        overlay = tmp / "overlay"
        work = {}
        for name, rel in (("skill", "json/player/PlayerSkillParam.json"), ("dict", "langbres/Dict_en.bres"),
                          ("stage", "stage/mini/sligB.bres"), ("equip", "scaleform/UI_Item_Equipment.bres"),
                          ("se2", "audio/Se2.xwb"), ("motion", "motion/tplayer.bres"),
                          ("fx", "effect/basic_effect.bres"), ("bgm2", "audio/BGM2.xwb")):
            r = pipe("export", rel, tmp / name)
            assert r.returncode == 0, r.stdout + r.stderr
            work[name] = tmp / name
        # ADPCM music: BGM2 track 0 (exported decoded) at half volume, re-encoded to MS-ADPCM on import
        p = work["bgm2"] / "waves" / "0000.wav"
        w = p.read_bytes()
        i = w.index(b"data")
        n = struct.unpack_from("<I", w, i + 4)[0]
        samples = array.array("h", w[i + 8:i + 8 + n])
        p.write_bytes(w[:i + 8] + array.array("h", [x // 2 for x in samples]).tobytes())
        # effect: ef_Cdus02c's cloud texture path renamed (same length) to a texture that does not exist
        p = work["fx"] / "effects" / "ef_Cdus02c.gfx.json"
        fx = json.loads(p.read_text(encoding="utf-8"))
        hits = [leaf for leaf in fx["leaves"] if leaf.get("string", "").endswith("ef_kumoW.dds")]
        assert hits, fx["leaves"][:5]
        for leaf in hits:
            leaf["string"] = leaf["string"].replace("ef_kumoW.dds", "ef_kumoX.dds")
        p.write_text(json.dumps(fx, indent=1) + "\n", encoding="utf-8")
        # animation: Eng00BombSet's root (Hips) translation keys raised 60 units
        p = work["motion"] / "anims" / "Eng00BombSet.rra.json"
        clip = json.loads(p.read_text(encoding="utf-8"))
        assert clip["tracks"][0]["joint"] == "Hips", clip["tracks"][0]["joint"]
        for key in clip["tracks"][0]["translation"]:
            key[2] += 60
        p.write_text(json.dumps(clip, indent=1) + "\n", encoding="utf-8")
        # audio: Se2 wave 0 at half volume and twice as long (the wave data region is rebuilt and realigned)
        p = work["se2"] / "waves" / "0000.wav"
        w = p.read_bytes()
        i = w.index(b"data")
        n = struct.unpack_from("<I", w, i + 4)[0]
        samples = array.array("h", w[i + 8:i + 8 + n])
        data = array.array("h", [x // 2 for x in samples]).tobytes() * 2
        p.write_bytes(w[:4] + struct.pack("<I", 36 + len(data)) + w[8:i] + b"data" + struct.pack("<I", len(data)) + data)
        # JSON
        p = work["skill"] / "payload.json"
        b = p.read_bytes()
        o = b'"kind_": "SKILL_W_SMASH",\n\t\t\t\t"button_": "A",\n\t\t\t\t"jobStyle_": "JOB_STYLE_WARRIOR",\n\t\t\t\t"costAP_": 35,'
        assert b.count(o) == 1, b.count(o)
        p.write_bytes(b.replace(o, o.replace(b"35,", b"12,")))
        # text
        p = work["dict"] / "files" / "Lang_en.lng"
        p.write_bytes(p.read_bytes().replace("has defeated".encode("utf-16-le"), "has DEFEATED".encode("utf-16-le")))
        # textures: DXT colour endpoints both magenta (RGB565 F81F), indices 0; DXT5 keeps its alpha half
        files = work["stage"] / "files"
        for dds in files.glob("*.dds"):
            d = bytearray(dds.read_bytes())
            fourcc, step, colour = bytes(d[84:88]), 0, 0
            if fourcc == b"DXT1": step, colour = 8, 0
            elif fourcc == b"DXT5": step, colour = 16, 8
            for off in range(128 + colour, len(d) - 7, step if step else len(d)):
                d[off:off + 8] = b"\x1f\xf8\x1f\xf8\0\0\0\0"
            dds.write_bytes(bytes(d))
        # model: the sky's .obj (every mesh block, local coordinates) raised 500 units
        p = work["stage"] / "models" / "00_sky.rrm.obj"
        lines = []
        for line in p.read_text(encoding="utf-8").splitlines():
            if line.startswith("v "):
                x, y, z = map(float, line.split()[1:4])
                line = f"v {x:.9g} {y + 500:.9g} {z:.9g}"
            lines.append(line)
        p.write_text("\n".join(lines) + "\n", encoding="utf-8")
        # navigation mesh: navi000.spd raised 250 units (per-triangle vertices; neighbour links kept)
        p = work["stage"] / "models" / "navi000.spd.obj"
        lines = []
        for line in p.read_text(encoding="utf-8").splitlines():
            if line.startswith("v "):
                x, y, z = map(float, line.split()[1:4])
                line = f"v {x:.9g} {y + 250:.9g} {z:.9g}"
            lines.append(line)
        p.write_text("\n".join(lines) + "\n", encoding="utf-8")
        # collision: the stage floor (sligB_Chit.ccp) raised 300 units (CCV vertices, CCB box recomputed)
        p = work["stage"] / "models" / "sligB_Chit.ccp.obj"
        lines = []
        for line in p.read_text(encoding="utf-8").splitlines():
            if line.startswith("v "):
                x, y, z = map(float, line.split()[1:4])
                line = f"v {x:.9g} {y + 300:.9g} {z:.9g}"
            lines.append(line)
        p.write_text("\n".join(lines) + "\n", encoding="utf-8")
        # UV animation: sligB.rrt's FA_UVA_waterfall_alp_003_ORDER006__0 V keys doubled (0 -> 15 becomes 0 -> 30)
        p = work["stage"] / "anims" / "sligB.rrt.json"
        uv = json.loads(p.read_text(encoding="utf-8"))
        fall = next(t for t in uv["tracks"] if t["name"] == "FA_UVA_waterfall_alp_003_ORDER006__0")
        assert fall["channels"][0][-1][:3] == [900, 0.0, 15.0], fall["channels"][0][-1]
        fall["channels"][0] = [[k[0], k[1], k[2] * 2, k[3], k[4]] for k in fall["channels"][0]]
        p.write_text(json.dumps(uv), encoding="utf-8")
        # gimmick path: sligB's raft route 01 moved +1000 in x with its second point removed (the file is rebuilt)
        p = work["stage"] / "paths" / "gligB_raftpath.gpt.json"
        gpt = json.loads(p.read_text(encoding="utf-8"))
        route = next(q for q in gpt["paths"] if q["name"] == "glig_raftpath01")
        assert len(route["points"]) == 155 and round(route["points"][0][0]) == 8099, route["points"][0]
        route["points"] = [[x + 1000, y, z] for x, y, z in route["points"][:1] + route["points"][2:]]
        p.write_text(json.dumps(gpt), encoding="utf-8")
        # script
        p = files / "stage_setting.nut"
        b = p.read_bytes()
        o = b'SetGimmickColor( "gfmo_001", POWER_COLOR_UNKNOWN );'
        assert b.count(o) >= 1, b.count(o)  # first block: settingID_ 0, the one the stage runs
        p.write_bytes(b.replace(o, b'SetGimmickColor( "gfmo_001", POWER_COLOR_WHITE );', 1))
        # movie: the AS2 string literal in Item_Equipment.sgfx
        movies = [m for m in (work["equip"] / "files").glob("*.sgfx") if b"value.x = " in m.read_bytes()]
        assert movies, "no movie with the trace string"
        for m in movies:  # Item_Equipment's own trace (the CLIK PopUpManager text is in every movie)
            m.write_bytes(m.read_bytes().replace(b"value.x = ", b"VALUE.X = "))
        for name in work:
            r = pipe("import", work[name], overlay)
            assert r.returncode == 0 and "changed True" in r.stdout, r.stdout + r.stderr
        r = pipe("verify", overlay)
        assert r.returncode == 0 and "verify: 0 problem(s)" in r.stdout, r.stdout + r.stderr
        ov = ("--data-overlay", overlay)
        out, _ = shot(SLIGB, "--play", "--countdown", "0", "--opponent-near", "200", "--passive-opponents",
                      "--test-skill", "1", "--probe-ground", "12806,-2092", *ov, size="160x120")
        assert "data overlay: json/player/PlayerSkillParam.json" in out and "uses Smash (SKILL_W_SMASH), AP -12" in out, out[-1500:]
        assert "probe-ground: (12806, -2092) floor 400.0" in out, out[-1500:]  # original floor 100
        assert "probe-nav: (12806, -2092) floor 350.1" in out, out[-1500:]     # original navmesh 100.1
        assert "path mover Raft gligAboat_001 on glig_raftpath01 -> glig_raftpath02 (154 points), travel 30s 20s, " \
            "dock wait 5s, moving collision, at (9099, -110, 6659)" in out, out[-1500:]  # original 155 points, x 8099
        out, _ = shot(SLIGB, "--play", "--countdown", "0", "--test-movers", "10", *ov, size="160x120")
        assert "uv: FA_UVA_waterfall_alp_003_ORDER006_ (mesh 0) offset 0.000, 10.667" in out, out[-1500:]  # was 5.333
        assert "uv: FA_UVA_waterfall_alp_002_ORDER004_ (mesh 0) offset 0.000, -1.067" in out  # unedited track
        out, px = shot(SLIGB, "--play", "--class", "warrior", "--countdown", "0", "--opponent-near", "200",
                       "--passive-opponents", "--test-attack", "20", *ov, size="320x180")
        assert re.search(r"^log: .*has DEFEATED", out, re.M), out[-1500:]
        assert "added 00_sky.rrm: 960 vertices, 464 triangles, bounds (-27000, -8788, -27000)..(27000, 34934, 27000)" \
            in out, out[-1500:]  # the sky moved up 500 (original y -9288..34434)
        magenta = sum(1 for p in px if p[0] > 150 and p[2] > 150 and p[1] < 90)
        assert magenta > len(px) // 4, magenta  # the stage's textures, repainted
        with tempfile.TemporaryDirectory() as t2:
            r = run(SLIGB, "--play", "--class", "warrior", "--countdown", "0", "--allies", "4", "--opponents", "4",
                    "--test-select", "wait:330,right,wait:20,enter,wait:40,enter,wait:40,right,wait:20,enter,wait:40",
                    "--size", "1280x720", "--screenshot", Path(t2) / "end.bmp", *ov)
        assert re.search(r"select sortie: toSortie job \d set \d tower gfmo_001", r.stdout), r.stdout[-1500:]
        save = tmp / "profile.json"
        run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070")
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120,right,right,wait:10,"
                      "enter,wait:30,esc,wait:40", *ov, size="320x180")
        assert "as2 trace: VALUE.X = 0" in out and "as2 trace: value.x = " not in out, out[-1500:]
        # audio: the runtime's own wave-bank reader decodes the edited entry (original 41,988 samples, rms 2225.6)
        # and a relocated later entry unchanged
        r = run("--export-wave", "Se2:0", tmp / "e0.wav", *ov)
        assert "header_samples=83976 decoded_samples=83976" in r.stdout and "rms=1112.8" in r.stdout, r.stdout + r.stderr
        r = run("--export-wave", "Se2:38", tmp / "e38.wav", *ov)
        r0 = run("--export-wave", "Se2:38", tmp / "o38.wav")
        assert (tmp / "e38.wav").read_bytes() == (tmp / "o38.wav").read_bytes(), r.stdout
        # animation: the posed character at frame 50 renders higher with the edited clip
        def centre_y(extra):
            out_, px_ = shot(DATA / "character/mini/tbod.bres", "--yaw", "200", "--pitch", "10", "--anim",
                             DATA / "motion/tplayer.bres", "--clip", "Eng00BombSet.rra", "--frame", "50", *extra,
                             size="320x320")
            bg = px_[0]
            ys = [i // 320 for i, q in enumerate(px_) if q != bg]
            return sum(ys) / len(ys), out_
        y0, _ = centre_y(())
        y1, out1 = centre_y(ov)
        assert "data overlay: motion/tplayer.bres" in out1 and "16/16 tracks bound" in out1, out1[-1000:]
        assert y1 < y0 - 10, (y0, y1)
        # effect: the runtime's effect loader resolves the edited texture name (original: 10 missing, all hud10)
        r = run("--gfx-check", *ov)
        assert "gfx ef_Cdus02c.gfx: texture [ef_kumoX.dds] not in the archive" in r.stdout, r.stdout[-1500:]
        assert "255 effects parsed, 0 failed" in r.stdout and "12 textures missing" in r.stdout, r.stdout[-500:]
        # ADPCM: the runtime decodes the re-encoded track at about half its original rms 5876.1, length and loop
        # unchanged (encoder fidelity on this track: about 31 dB SNR against the intended signal)
        r = run("--export-wave", "BGM2:0", tmp / "bgm0.wav", *ov)
        m = re.search(r"header_samples=9026048 decoded_samples=9026048 loop=306560\+8718848 rms=([\d.]+)", r.stdout)
        assert m and abs(float(m.group(1)) - 5876.1 / 2) < 60, r.stdout + r.stderr


def test_gate_trap_box_open_action_cycle():
    # gimmick_castle_gate.json (RECOVERED): the "open" TrapBox (centre (0,0,-250), extents (400,300,500) in the gate
    # frame) starts the "open" action - phase +240/s to 400, speed -4 at tick 180, trigger re-armed at 220. Idle on
    # sligB: the Black bots spawn in their castle area (RECOVERED placement, work/claude/extract_20261110/FINDINGS.md
    # section 13) and pass through their own gate's box, so it opens and closes again; the White player stands in its
    # castle area (x ~15747), outside its gate's box (gate x 14367), so the White gate never opens. Who may open a gate
    # (team ENEMY excluded) is INFERRED from the 9 shipped trap kinds; phase -> door frame is INFERRED.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--test-movers", "12", size="160x120")
    events = re.findall(r"^gate: (\w+) (open action|fully open|closed)$", out, re.M)
    black = [e for s, e in events if s == "Black"]
    assert black[:3] == ["open action", "fully open", "closed"], events
    assert not [e for s, e in events if s == "White"], events


def test_circuit_damage_movers_and_fixed_hit():
    # CircuitDamage (RECOVERED, docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md): sea family (sseaB, param9_ 0) rides six
    # numbered paths of its block at ((N-1)*spacing + last) / param<(id-1)%6>_ (4 s each), waiting param6_ 30 s only
    # before its configured first leg; dark family (sdarB, param9_ 1) rides four paths, waiting param7_ before each.
    out, _ = shot(DATA / "stage/mini/sseaB.bres", "--play", "--countdown", "0", "--test-movers", "9", size="160x120")
    assert "path mover CircuitDamage gcirc01_002 on gseaB_circpath04 -> gseaB_circpath05 -> gseaB_circpath06 -> " \
        "gseaB_circpath01 -> gseaB_circpath02 -> gseaB_circpath03, speeds 1700 2057 1878 2107 1690 1764, waits 30.0 " \
        "0.0 0.0 0.0 0.0 0.0" in out, out[-2500:]
    assert "path mover gcirc01_001: arrived, next gseaB_circpath02 after 0 s" in out, out[-2500:]
    # Collision enable (RECOVERED 58766F / 5854B9, work/claude/extract_20261110/FINDINGS.md section 5): the hit is on
    # from 5/60 s into a leg until the leg ends, then off for the wait, and on again for the next leg.
    flips = re.findall(r"path mover gcirc01_001: (hit enabled|hit disabled|arrived)", out)
    assert flips[:5] == ["hit enabled", "arrived", "hit disabled", "hit enabled", "arrived"], flips
    out, _ = shot(DATA / "stage/mini/sdarB.bres", "--play", "--countdown", "0", "--test-movers", "6",
                  "--ride-mover", "0", size="160x120")
    assert "path mover CircuitDamage gcirc01_001 on gdarB_circpath01 -> gdarB_circpath02 -> gdarB_circpath03 -> " \
        "gdarB_circpath04, speeds 1140 1602 1393 1306, waits 1.3 1.3 1.3 1.3" in out, out[-2500:]
    assert not re.search(r"on gdarB_circpath0\d.*gdarB_circpath05", out)
    # Dropped onto mover 0: H_Circuit_Damage (radius 310 at (0,90,200)) takes fparam0_ 50 HP as is (80 -> 30), then the
    # blowRadius_ 310 / blowRate_ 3 reaction. One hit: the per-target counter (180 updates) blocks a repeat.
    hits = re.findall(r"hit: gcirc01_001 H_Circuit_Damage -> Player 50\.00 damage \(gimmick\), hp ([\d.]+)/80", out)
    assert hits[:1] == ["30.0"], out[-2500:]
    assert "reaction: Player blownoff" in out


def test_stage_path_movers_rafts_and_fish():
    # Stage .gpt paths drive Raft and Fish gimmicks (docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md). sligB is the A/B
    # raft layout: RECOVERED traversal 01 -> 02 -> 01 by number, param0_/param1_ travel 30 / 20 s, param6_ dock wait
    # 5 s, 2 s ramps. The hull is a moving collision: a fighter on the deck is carried, across the leg change too.
    out, _ = shot(SLIGB, "--play", "--countdown", "0", "--test-movers", "46", "--ride-mover", "0", size="160x120")
    assert "path mover Raft gligAboat_001 on glig_raftpath01 -> glig_raftpath02 (155 points), travel 30s 20s, dock " \
        "wait 5s, moving collision, at (8099, -110, 6659)" in out, out[-2000:]
    assert "path mover Raft gligAboat_002 on glig_raftpath02 -> glig_raftpath01 (119 points), travel 20s 30s" in out
    assert "75 stage gimmicks drawn, 60 with collision" in out, out[-2000:]
    # boat 2 arrives after 5 + 20 s, boat 1 after 5 + 30 s; both then wait 5 s and start the other path
    arrivals = re.findall(r"path mover (gligAboat_00\d): arrived, next (glig_raftpath0\d) after 5 s", out)
    assert arrivals == [("gligAboat_002", "glig_raftpath01"), ("gligAboat_001", "glig_raftpath02")], arrivals
    end = re.search(r"movers end: Raft gligAboat_001 on glig_raftpath02 at \((-?\d+), (-?\d+), (-?\d+)\)", out)
    ride = re.search(r"movers: player \((-?\d+), (-?\d+), (-?\d+)\) ground -> \((-?\d+), (-?\d+), (-?\d+)\) ground", out)
    assert end and ride, out[-2000:]
    bx, by, bz = map(int, end.groups())
    px0, py0, pz0, px, py, pz = map(int, ride.groups())
    assert (px0, pz0) == (8099, 6659) and abs(px - bx) <= 2 and abs(pz - bz) <= 2, (ride.groups(), end.groups())
    assert 150 < py - by < 220, (py, by)  # standing on the deck, not in the water
    # Fish (sseaA): each swims the loop named after its tag at param0_ units/s; param5_ picks the model.
    out, _ = shot(DATA / "stage/mini/sseaA.bres", "--play", "--countdown", "0", "--test-movers", "3", size="160x120")
    assert "play: 19 stage paths (.gpt)" in out, out[-2000:]
    assert "path mover Fish gseaAfis04_001 on gseaAfis04_001 (305 points, loop), speed 500" in out, out[-2000:]
    assert "gimmick gseaAfis01_006: no stage path gseaAfis01_006 (hidden)" in out
    starts = dict(re.findall(r"movers start: Fish (\S+) on \S+ at (\([^)]*\))", out))
    ends = dict(re.findall(r"movers end: Fish (\S+) on \S+ at (\([^)]*\))", out))
    assert len(starts) == 17 and all(starts[k] != ends[k] for k in starts), (starts, ends)


def test_ui_dressup_mannequin_preview():
    # The native draws the class in the candidate loadout behind the movie (CBBC40 preview work); here a data-only Game
    # renders it into the right-hand band (x 832..1102, y 190..460 at 1280 x 720; INFERRED placement). Hovering another
    # weapon substitutes it: a different loadout key and a different picture.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070")
        shots = []
        for keys in ("", ",right,right,wait:20"):
            out, px = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                           "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120" + keys, size="1280x720")
            assert "host vsc_cus: as2 0 errors" in out, out[-2500:]
            shots.append((out, [px[y * 1280 + x] for y in range(200, 450) for x in range(840, 1100)]))
    m = re.findall(r"dressup: preview preview:warrior\|\S*weapon=(\S+) (\d+) covered pixels", shots[1][0])
    assert m and m[0][0] == "ITEM_WEPON_NON_0000" and int(m[0][1]) > 10000, shots[1][0][-2500:]
    assert any(w == "ITEM_WEPON_0070" and int(c) > 10000 for w, c in m), m
    # The character's dark armour in the band (the backdrop there is bright stone), and the two pictures differ.
    dark = [sum(1 for p in band if max(p) < 60) for _, band in shots]
    assert all(d > 1500 for d in dark), dark
    diff = sum(1 for a, b in zip(shots[0][1], shots[1][1]) if sum(abs(x - y) for x, y in zip(a, b)) > 60)
    assert diff > 500, diff


def test_ui_dressup_item_thumbnails():
    # Each grid cell loads img://menu<i>x192x96 at startup (block_063); the cell's update() calls the native
    # iconUpdate(dispIndex, value) (block_089). The host renders the item's part model (DataID_White_Man) into that
    # cell's image, shown at half size (a 96 x 48 slot; measured), and shows the cell's image clip (the movie keeps
    # it hidden: the native does it - INFERRED). The weapon tab holds three weapons in cells 0..2.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070", "--grant", "ITEM_HEAD_0170")
        out, px = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                       "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120", size="1280x720")
    for cell, item, model in ((0, "ITEM_WEPON_NON_0000", "cwea050"), (1, "ITEM_WEPON_0000", "cwea000"),
                              (2, "ITEM_WEPON_0070", "cwea001")):
        assert re.search(rf"dressup: icon cell {cell} {item} \(u\d+\) model {model}", out), (cell, out[-2500:])
        m = re.search(rf"dressup: thumbnail {model} 192x96, (\d+) covered pixels", out)
        assert m and int(m.group(1)) > 3000, (model, out[-2500:])
    assert "host vsc_cus: as2 0 errors" in out
    # The cells (y 265..330 at 1280 x 720): the three item cells draw the models (pixels unlike the dark cell
    # face), the empty cells to their right stay plain.
    def busy(x0, x1):
        cell = [px[y * 1280 + x] for y in range(272, 318) for x in range(x0, x1)]
        return sum(1 for p in cell if max(p) - min(p) > 25 or max(p) > 120)
    filled = [busy(120 + 95 * i, 190 + 95 * i) for i in range(3)]
    empty = [busy(120 + 95 * i, 190 + 95 * i) for i in (3, 4)]
    assert all(f > 30 for f in filled) and all(e < 20 for e in empty), (filled, empty)  # grey sword: low contrast
    # Rows past the first: iconUpdate's dispIndex is row-major and equals the img://menu<i> cell (cell 5 =
    # item25Button21); with eight weapons the second row draws. Then the head tab (RB x3): helmet thumbnails.
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        run("--save-file", save, "--class", "warrior", *[a for i in ("0045", "0050", "0055", "0060", "0065", "0070")
                                                          for a in ("--grant", f"ITEM_WEPON_{i}")])
        out, px = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                       "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120", size="1280x720")
        assert "dressup: cell image 5 -> inventory.tabList.item25Button21.dummy" in out, out[-2500:]
        assert re.search(r"dressup: icon cell 7 ITEM_WEPON_0070 \(u\d+\) model cwea001", out), out[-2500:]
        row2 = [busy(120 + 95 * i, 190 + 95 * i) for i in range(3)]
        assert all(sum(1 for y in range(355, 400) for x in range(120 + 95 * i, 190 + 95 * i)
                       if max(px[y * 1280 + x]) - min(px[y * 1280 + x]) > 25 or max(px[y * 1280 + x]) > 120) > 30
                   for i in range(3)), row2
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120,rb,wait:20,rb,wait:20,rb,"
                      "wait:40", size="320x180")
        assert re.search(r"dressup: icon cell 0 ITEM_HEAD_0000 \(u\d+\) model cmet011", out), out[-2500:]
        m = re.search(r"dressup: thumbnail cmet011 192x96, (\d+) covered pixels", out)
        assert m and int(m.group(1)) > 1000 and "host vsc_cus: as2 0 errors" in out, out[-2500:]


def test_ui_dressup_status_panel_compares():
    # Moving the grid cursor sets the cell's CLIK `selected` (Gemini Slot accessor -> super.__set__selected, which
    # needs accessors to run with their prototype's super) -> "select" -> cursorIn(part, handle) -> the native
    # status update: _global.setInfomation(src, dst) with the six character values (getCharaStatusName labels
    # TXCNA00501..506) for the current and the candidate loadout, and the item card ("#TXMIR00030,1" -> "(MAX 1)").
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070", "--grant", "ITEM_HEAD_0170")
        out, px = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                       "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120,right,right,wait:20",
                       size="1280x720")
    assert "dressup: cursor weapon ITEM_WEPON_0070" in out, out[-2500:]
    assert "dressup: status 100 0 100 50 100 100 -> 418 0 100 50 100 100" in out, out[-2500:]
    labels = sum(1 for y in range(55, 180) for x in range(800, 960) if min(px[y * 1280 + x]) > 200)
    assert labels > 400, labels  # the six status labels (white) in the top-right panel
    card = sum(1 for y in range(490, 530) for x in range(975, 1240) if min(px[y * 1280 + x]) > 200)
    assert card > 150, card      # item card: "Sword of Darkness" and its Attack row


def test_ui_dressup_equip_save_return_and_match():
    # End to end on the original screens, real input only: Play -> Dress-Up (UI_Item_Equipment), equip Sword of
    # Darkness from the grid, Esc -> the movie's own Yes/No caution dialog (waitConfirm), Enter = Yes -> save
    # (atomic JSON) -> completeSaved -> finishExit -> ending -> end event -> close -> the flow's Play menu again.
    # A later process's match then uses the saved weapon (model + stats).
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        run("--save-file", save, "--class", "warrior", "--grant", "ITEM_WEPON_0070", "--grant", "ITEM_HEAD_0170")
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_gameplay", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,down,down,down,down,down,wait:10,enter,wait:120,right,right,wait:10,"
                      "enter,wait:30,esc,wait:40,enter,wait:150", size="640x360")
        for line in ("dressup: equipItem weapon=ITEM_WEPON_0070 (Sword of Darkness), unsaved",
                     "SE_SYS_WARNING_DIALOG", "dressup: saved ", "dressup: completeSaved", "dressup: close",
                     "ui host screen vsc_cus closed", "ui host screen vsc_cus returned"):
            assert line in out, (line, out[-3000:])
        assert out.index("dressup: saved ") < out.index("dressup: completeSaved") < out.index("dressup: close")
        tail = out[out.index("ui host screen vsc_cus returned"):]
        assert "ui open gamePlay" in tail and "ui select gamePlay 6 $TXMMA00004" in tail, tail[:1500]
        assert catalog_loadout(json.loads(save.read_text(encoding="utf-8")), "warrior") == {"weapon": "ITEM_WEPON_0070"}
        out, _ = shot(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0",
                      "--test-match", "1", "--save-file", save, size="160x120")
        assert "play: loadout weapon=ITEM_WEPON_0070 (Sword of Darkness)" in out and "weapon cwea001" in out, out[-1500:]


def test_ui_options_change_save_return_and_match():
    # Main Menu -> Help & Options (vsc_hel) opens the original UI_option movie (_global.startup("menu")). Settings:
    # Music Volume left x2 (slider 10 -> 8, settingData.setBGMVolume live), Exit -> confirmLeave -> the movie's own
    # Yes/No dialog -> Yes -> _root.save -> saveComplete -> options menu; Esc -> close -> the flow's main menu.
    # A later match reads the saved volume (BGM gain 0.8).
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        out, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--save-file", save, "--movie-advance", "30",
                      "--movie-input", "down,down,down,down,wait:10,enter,wait:90,enter,wait:60,down,wait:10,left,"
                      "wait:10,left,wait:10,down,down,down,down,down,wait:10,enter,wait:60,enter,wait:200,esc,wait:150",
                      size="640x360")
        for line in ("options: started (startup menu)", "options: BGMVolume = 9 (unsaved)",
                     "options: BGMVolume = 8 (unsaved)", "options: confirmLeave: dialog SettingSaveCaution $TXCDI00021",
                     "SE_SYS_WARNING_DIALOG",
                     "options: confirmLeave: yes", "options: saved ", "options: save complete", "options: close",
                     "ui host screen vsc_hel closed", "ui host screen vsc_hel returned"):
            assert line in out, (line, out[-3000:])
        assert "ui open mainWif" in out[out.index("ui host screen vsc_hel returned"):]
        assert json.loads(save.read_text(encoding="utf-8"))["settings"]["BGMVolume"] == 8
        out, _ = shot(DATA / "stage/mini/sligB.bres", "--play", "--class", "warrior", "--countdown", "0",
                      "--test-match", "1", "--save-file", save, size="160x120")
        assert "play: settings BGM 0.8, SE 1.0, voice 1.0, camera reverse 0" in out, out[-1500:]


def _shot_env(env, *args, size):
    import os
    saved = {k: os.environ.get(k) for k in env}
    os.environ.update(env)
    try:
        return shot(*args, size=size)
    finally:
        for k, v in saved.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v


def test_ui_nine_slice_and_color_transforms():
    # DefineScalingGrid on a scaled sprite keeps its corners at authored size. Vector shapes are sliced by mapping
    # their outlines; bitmap-filled shapes are drawn once per grid cell with the cell's affine transform (GFx slices
    # bitmap fills; INFERRED, see docs). HW_NO_SCALE9_BITMAP draws the old stretched bitmap for comparison.
    sel = ("--ui", "movie", "--movie", "UI_Select.bres#Select.sgfx", "--movie-advance", "120")
    out, on = shot(*sel, size="1280x720")
    assert "ui nine-slice shapes drawn: 0 vector, 1 bitmap" in out, out[-600:]
    out, off = _shot_env({"HW_NO_SCALE9_BITMAP": "1"}, *sel, size="1280x720")
    assert "1 vector, 0 bitmap" in out, out[-600:]  # the old path: outline-mapped, bitmap fill stretched
    orange = lambda p: p[0] > 180 and 50 < p[1] < 170 and p[2] < 90
    # The class panel frame (117x102 px bitmap, 28.5 px corners, scaled ~4.5x): its orange border keeps its
    # authored ~1-2 px thickness at the frame edge instead of being stretched to ~6 px.
    sliced = [x for x in range(360, 520) if orange(on[320 * 1280 + x])]
    stretched = [x for x in range(360, 520) if orange(off[320 * 1280 + x])]
    assert 1 <= len(sliced) <= 3 and len(stretched) >= 5 and sliced[0] < stretched[0], (sliced, stretched)

    # Inventory scrollbar: one vector and one bitmap grid shape; the thumb's rounded cap keeps its authored height.
    inv = ("--ui", "movie", "--movie", "UI_Item_Equipment.bres#Item_Equipment.sgfx", "--movie-advance", "120")
    out, on = shot(*inv, size="1280x720")
    assert "ui nine-slice shapes drawn: 1 vector, 1 bitmap" in out, out[-600:]
    out, off = _shot_env({"HW_NO_SCALE9_BITMAP": "1"}, *inv, size="1280x720")

    def cap_rows(px):  # rows from the thumb's top until it reaches full width
        widths = [sum(1 for x in range(605, 627) if orange(px[y * 1280 + x])) for y in range(280, 385)]
        rows = [w for w in widths if w]
        return next(i for i, w in enumerate(rows) if w == max(rows))
    assert cap_rows(on) < cap_rows(off), (cap_rows(on), cap_rows(off))

    # Colour transforms (PlaceObject cxform, tinted bitmaps): the main menu backdrop's tinted layers, against a Happy
    # Clone series (v3_menu_00..23.png, 4 s apart, 2026-11-02). Each clone frame is compared with our frame 450, its
    # best phase match: over the pixels the tints change (live news panels, menu and key help masked), tinted is
    # closer than untinted (HW_NO_CXFORM) for every clone frame (measured: about 17-19 vs 27-29 mean abs error).
    import numpy as np
    from PIL import Image
    mm = ("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "450")
    out, on = shot(*mm, size="1280x720")
    m = re.search(r"colour-transformed bitmaps: (\d+)", out)
    assert m and int(m.group(1)) >= 3, out[-600:]
    out, off = _shot_env({"HW_NO_CXFORM": "1"}, *mm, size="1280x720")
    assert "colour-transformed bitmaps: 0" in out
    on = np.array(on, dtype=np.int16).reshape(720, 1280, 3)
    off = np.array(off, dtype=np.int16).reshape(720, 1280, 3)
    mask = np.abs(on - off).max(2) > 16
    mask[60:590, 605:1130] = False  # live news panels (ours: local fixture)
    mask[100:430, 60:540] = False   # menu buttons
    mask[0:110, 0:490] = False      # title bar
    mask[635:, :] = False           # key-help bar
    assert mask.sum() > 5000, int(mask.sum())
    errs = []
    for f in sorted((CLONE).glob("v3_menu_*.png")):
        c = np.asarray(Image.open(f).convert("RGB"), dtype=np.int16)
        errs.append((float(np.abs(on - c).mean(2)[mask].mean()), float(np.abs(off - c).mean(2)[mask].mean())))
    assert len(errs) == 24, len(errs)
    assert all(a < b - 5 for a, b in errs), errs
    assert min(a for a, _ in errs) < 22, errs


def test_ui_no_literal_key_placeholders():
    # Every string of the language (--movie-string '*'): [action] tokens expand through KeyboardCustomize ->
    # KEYNAME_*. What is left after expansion is either a runtime data slot ([%1], [Item_set_name], [Player1GamerTag]
    # ...), console pad tokens only in console tips (TXTIP*, which PC replaces with PXTIP*: the loading screen picks
    # the override), or [camTurn] (one Controls row the original's page does not show; no field or alias for it in the
    # executable: KEYBOARD_NATIVE_CONTRACT.md). The compiled fields (Codex) resolve the rest: [camUp] / [camDown]
    # wheel, [skillChange_mouse] Space, [JoinTeamSkill] T, [move] the four directional keys (composite: ours).
    out, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "2", "--movie-string", "*",
                  size="320x180")
    left = {m.group(1): m.group(2).split() for m in
            re.finditer(r"^movie strings: token \[(.+?)\] left in \d+ strings: (.*?)( \.\.\.)?$", out, re.M)}
    assert re.search(r"movie strings: 9333 keys, \d+ with \[tokens\]", out), out[-800:]
    pad = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "BACK", "START"}
    unresolved = {"camTurn"}
    assert not {"move", "camUp", "camDown", "JoinTeamSkill", "skillChange_mouse"} & set(left), left
    assert left.get("camTurn") == ["CUSTOMIZE_38"], left.get("camTurn")
    out3, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "2", "--movie-string",
                   "PXHTH00002", "--movie-string", "PXHTH00005", "--movie-string", "CUSTOMIZE_46", size="320x180")
    # Zoom keys from the account layer (the clone's X / C); skillChange_mouse keeps its compiled Space.
    assert "PXHTH00002 = [ X ][ C ]" in out3 and "Hold down [ SPACE ] and click" in out3, out3[-600:]
    assert "CUSTOMIZE_46 = [ T ]" in out3
    for tok, keys in left.items():
        if tok in pad:
            assert all(k.startswith("TXTIP") for k in keys), (tok, keys)
        elif tok in unresolved:
            assert all(k.startswith(("CUSTOMIZE_", "PXHTH", "DXHTH", "DXTMA")) for k in keys), (tok, keys)
    # Every console tip with a pad token has its PC replacement, which has none.
    tips = sorted({k for t in pad if t in left for k in left[t]})
    out2, _ = shot("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "2",
                   *[a for k in tips for a in ("--movie-string", "PX" + k[2:])], size="320x180")
    for k in tips:
        line = next(l for l in out2.splitlines() if l.startswith(f"movie string PX{k[2:]} = "))
        assert f"[PX{k[2:]}]" not in line and not re.search(r"\[(A|B|X|Y|LB|RB|LT|RT|LS|RS|BACK)\]", line), line
    # Action tokens the PC strings use and the bindings know are all expanded: none of these may be left.
    known = {"mapMenu", "attack", "shot", "gimmick", "specialAttack", "skillA", "skillB", "teamSkill", "skillChange",
             "gameMenu", "voiceMacro", "camReset", "gimReload", "gimGetOff", "mouse1", "MOUSE1", "space"}
    assert not known & set(left), known & set(left)


CLONE = ROOT / "work/claude/goal/clone"  # Happy Clone (PC 1.70) captures, user-approved, read-only reference


def _white_mask(px, box, width=1280):
    x0, y0, x1, y1 = box
    return [min(px[y * width + x]) > 200 for y in range(y0, y1) for x in range(x0, x1)]


def _iou(a, b):
    inter = sum(1 for x, y in zip(a, b) if x and y)
    union = sum(1 for x, y in zip(a, b) if x or y)
    return inter / union if union else 1.0


def _clone_px(name):
    from PIL import Image
    return list(Image.open(CLONE / name).convert("RGB").getdata())


_OPTIONS = ("--ui", "flow", "--flow-scene", "vsc_mainmenu", "--movie-advance", "30", "--movie-input")
_TO_HELP = "down,down,down,down,wait:10,enter,wait:90"


def test_ui_options_screens_match_clone():
    # Help & Options against the PC original (Happy Clone captures v2_options.png / v2_controls.png, 2026-11-02):
    # the menu has no "Save Game" (disableSaveButton, INFERRED from the capture), and the Controls page's key column
    # matches for every key the data and the original agree on. Its CUSTOMIZE_nn rows resolve by binding-field index
    # (34 = move left, 35 = move back), as the original shows them. Guard/Shoot, Default Angle, Map and Zoom In/Out
    # differ by design: the original applies its launcher/account overlay (MOUSE2 / Q / TAB / X / C); we show the
    # compiled + shipped-table layers (SPACE / MOUSE3 / M / wheel up / wheel down; KEYBOARD_NATIVE_CONTRACT.md).
    with tempfile.TemporaryDirectory() as tmp:
        save = Path(tmp) / "profile.json"
        _, menu = shot(*_OPTIONS, _TO_HELP, "--save-file", save, size="1280x720")
        _, ctl = shot(*_OPTIONS, _TO_HELP + ",down,down,wait:10,enter,wait:90", "--save-file", save, size="1280x720")
    clone_menu, clone_ctl = _clone_px("v2_options.png"), _clone_px("v2_controls.png")
    for y in (148, 227, 306, 385, 464):  # Settings, How to Play, Controls, Credits, Back (no Save Game row)
        score = _iou(_white_mask(menu, (130, y - 18, 400, y + 18)), _white_mask(clone_menu, (130, y - 18, 400, y + 18)))
        assert score > 0.2, (y, score)
    same = {"W": (530, 228), "S": (530, 270), "A": (530, 312), "D": (530, 354), "MOUSE1": (530, 396), "T": (530, 438),
            "E": (930, 228), "V": (930, 396), "ESC": (930, 438),
            # The account layer, Happy Clone's bindings by default (user decision 2026-11-03): every row now matches.
            "MOUSE2": (530, 480), "X": (930, 270), "C": (930, 312), "Q": (930, 354), "TAB": (930, 480)}
    for key, (x, y) in same.items():
        box = (x - 80, y - 14, x + 80, y + 14)
        score = _iou(_white_mask(ctl, box), _white_mask(clone_ctl, box))
        assert score > 0.15, (key, score)
    # Key-help row (the movie's own Gemini.KeyHelp.State: Accept / Cancel). Was empty: option.sgfx's keyhelp import
    # slot was already copied for dialog.swf, so the slot stayed undefined (now an alias, sgfx_link.cpp). With the
    # Happy Clone profile's +48 key-help adjustment (accepted measured approximation) it lines up with the original.
    with tempfile.TemporaryDirectory() as tmp:
        out, kh = shot(*_OPTIONS, _TO_HELP, "--save-file", Path(tmp) / "p.json", "--profile", "clone", "--movie-get",
                       "host:option.option_key.keyHelp.btn1.text1.style_select_textField.text", size="1280x720")
    assert "keyHelp.btn1.text1.style_select_textField.text = #TXKBB00001" in out, out[-800:]
    score = _iou(_white_mask(kh, (900, 645, 1180, 685)), _white_mask(clone_menu, (900, 645, 1180, 685)))
    assert score > 0.15, score  # same text scores 0.16-0.47 on these captures; unadjusted (48 px off) it was 0.09


def test_ui_dialog_layout_matches_clone():
    # The Gemini MultiDialog (UI_dialog, imported into option.sgfx) lays itself out in populateUI: centred on the
    # stage, frame = union of its cells + padding, nine-sliced bitmap frame. Fixed: with (clip) { _x = ... } wrote to
    # the dialog instead of the clip, flash.geom.Point had no clone (every cell 0x0), the import linker dropped image
    # id 0 (frame and buttons drew another movie's controller picture). Compared with the original's dialogs
    # (v2_dialog_mission.png: frame x 296..982, 1-2 px border): ours is centred, about as wide, thin-bordered.
    seq = (_TO_HELP + ",enter,wait:60,down,wait:10,left,wait:10,left,wait:10,down,down,down,down,down,wait:10,"
           "enter,wait:30")
    with tempfile.TemporaryDirectory() as tmp:
        out, px = shot(*_OPTIONS, seq, "--save-file", Path(tmp) / "p.json", "--movie-get",
                       "host:popup2.messageField.textField.text", "--movie-get", "host:popup2._x", size="1280x720")
    assert "host:popup2.messageField.textField.text = $TXCDI00021" in out and "host:popup2._x = 640" in out, out[-800:]
    orange = lambda p: p[0] > 170 and 50 < p[1] < 170 and p[2] < 90

    def frame_edges(pixels, y=300):
        xs = [x for x in range(150, 1130) if orange(pixels[y * 1280 + x])]
        left = [x for x in xs if x < 450]  # outer thirds: the caution icon in the middle is orange too
        right = [x for x in xs if x > 830]
        return left[0], left[-1], right[0], right[-1]
    l0, l1, r0, r1 = frame_edges(px)
    c0, c1, d0, d1 = frame_edges(_clone_px("v2_dialog_mission.png"))
    assert abs((l0 + r1) / 2 - 640) <= 3 and abs((c0 + d1) / 2 - 640) <= 3, (l0, r1, c0, d1)
    assert l1 - l0 <= 3 and r1 - r0 <= 3, (l0, l1, r0, r1)  # thin border, as the original's
    assert abs((r1 - l0) - (d1 - c0)) <= 40, (r1 - l0, d1 - c0)  # same width within 40 px (text width)
    # Yes / No are the sword buttons (orange blade on Yes), not the controller picture (large white areas).
    yes = [px[y * 1280 + x] for y in range(450, 500) for x in range(410, 610)]
    assert sum(1 for p in yes if orange(p)) > 300 and sum(1 for p in yes if min(p) > 230) < 800
    # The frame is a bitmap nine-slice (dialog_IC.dds): stretched instead (old path) its border is far thicker than
    # the original's, so the thin border above is the slicing, checked against the clone.
    with tempfile.TemporaryDirectory() as tmp:
        _, st = _shot_env({"HW_NO_SCALE9_BITMAP": "1"}, *_OPTIONS, seq, "--save-file", Path(tmp) / "p.json",
                          size="1280x720")
    xs = [x for x in range(150, 450) if orange(st[300 * 1280 + x])]
    assert len(xs) >= 6, xs


def _synthetic_filter_swf(path):
    # A minimal uncompressed SWF (FWS 10, 900 x 400 px): one 50 px square (200, 60, 60) placed 18 times.
    # Row 1 (y 100): reference, bevel (inner), gradient glow, gradient bevel (inner, blue / clear / yellow), convolution (x2 centre tap),
    # colour matrix (R <-> B), inner glow (yellow), knockout drop shadow, inner drop shadow.
    # Row 2 (y 300): over a green (40, 200, 120) field, blend modes 3 multiply, 4 screen, 5 lighten, 6 darken,
    # 7 difference, 8 add, 9 subtract, 13 overlay, 14 hardlight.
    import struct

    class Bits:
        def __init__(self):
            self.b = []

        def ub(self, v, n):
            self.b += [(v >> (n - 1 - i)) & 1 for i in range(n)]

        def sb(self, v, n):
            self.ub(v & ((1 << n) - 1), n)

        def bytes(self):
            b = self.b + [0] * (-len(self.b) % 8)
            return bytes(int("".join(map(str, b[i:i + 8])), 2) for i in range(0, len(b), 8))

    def nbits(*vals):
        return max(max(abs(v) for v in vals).bit_length() + 1, 2)

    def rect(x0, x1, y0, y1):
        w = Bits(); n = nbits(x0, x1, y0, y1); w.ub(n, 5)
        for v in (x0, x1, y0, y1): w.sb(v, n)
        return w.bytes()

    def matrix(tx, ty):
        w = Bits(); w.ub(0, 1); w.ub(0, 1); n = nbits(tx, ty); w.ub(n, 5); w.sb(tx, n); w.sb(ty, n)
        return w.bytes()

    def tag(code, body):
        return struct.pack("<HI", (code << 6) | 0x3F, len(body)) + body

    def square(cid, half, rgb):
        body = struct.pack("<H", cid) + rect(-half, half, -half, half) + bytes([1, 0, *rgb, 0])  # 1 solid fill, 0 lines
        w = Bits(); w.ub(1, 4); w.ub(0, 4)  # NumFillBits 1, NumLineBits 0
        w.ub(0, 1); w.ub(0b00101, 5)  # style change: fill style 1 + move to
        n = nbits(half); w.ub(n, 5); w.sb(-half, n); w.sb(-half, n); w.ub(1, 1)
        for dx, dy in ((2 * half, 0), (0, 2 * half), (-2 * half, 0), (0, -2 * half)):
            m = nbits(dx, dy); w.ub(1, 1); w.ub(1, 1); w.ub(m - 2, 4); w.ub(1, 1); w.sb(dx, m); w.sb(dy, m)
        w.ub(0, 6)  # end of shape
        return tag(2, body + w.bytes())

    fx = lambda v: struct.pack("<i", int(round(v * 65536)))
    fx8 = lambda v: struct.pack("<h", int(round(v * 256)))
    flt = lambda v: struct.pack("<f", v)
    rgba = lambda r, g, b, a=255: bytes([r, g, b, a])
    angle = 0.7853981
    filters = [
        [],
        [bytes([3]) + rgba(0, 0, 0) + rgba(255, 255, 255) + fx(4) + fx(4) + fx(angle) + fx(4) + fx8(1) + bytes([0x80 | 0x20 | 1])],
        [bytes([4, 2]) + rgba(0, 255, 0, 0) + rgba(0, 255, 0) + bytes([0, 255]) + fx(12) + fx(12) + fx(0) + fx(0) + fx8(2) + bytes([0x20 | 1])],
        [bytes([7, 3]) + rgba(0, 0, 255) + rgba(0, 0, 0, 0) + rgba(255, 255, 0) + bytes([0, 128, 255]) + fx(4) + fx(4) + fx(angle) + fx(4)
         + fx8(1) + bytes([0x80 | 0x20 | 1])],
        [bytes([5, 3, 3]) + flt(1) + flt(0) + b"".join(flt(v) for v in (0, 0, 0, 0, 2, 0, 0, 0, 0)) + rgba(0, 0, 0, 0) + bytes([0x03])],
        [bytes([6]) + b"".join(flt(v) for v in (0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0))],
        [bytes([2]) + rgba(255, 255, 0) + fx(12) + fx(12) + fx8(2) + bytes([0x80 | 0x20 | 1])],
        [bytes([0]) + rgba(0, 0, 0) + fx(6) + fx(6) + fx(angle) + fx(10) + fx8(1) + bytes([0x40 | 0x20 | 1])],
        [bytes([0]) + rgba(0, 0, 0) + fx(4) + fx(4) + fx(angle) + fx(8) + fx8(1) + bytes([0x80 | 0x20 | 1])],
    ]
    tags = tag(9, bytes([255, 255, 255])) + square(1, 500, (200, 60, 60)) + square(2, 9000, (40, 200, 120))
    depth = 1
    tags += tag(26, bytes([0x06]) + struct.pack("<HH", depth, 2) + matrix(9000, 6000))  # field: covers the stage
    for i, fl in enumerate(filters):
        depth += 1
        body = bytes([0x06, 0x01 if fl else 0]) + struct.pack("<HH", depth, 1) + matrix((50 + 100 * i) * 20, 100 * 20)
        if fl: body += bytes([len(fl)]) + b"".join(fl)
        tags += tag(70, body)
    for i, mode in enumerate((3, 4, 5, 6, 7, 8, 9, 13, 14)):
        depth += 1
        tags += tag(70, bytes([0x06, 0x02]) + struct.pack("<HH", depth, 1) + matrix((50 + 100 * i) * 20, 300 * 20) + bytes([mode]))
    tags += tag(1, b"") + struct.pack("<H", 0)
    head = rect(0, 900 * 20, 0, 400 * 20) + struct.pack("<HH", 24 << 8, 1)
    data = b"FWS" + bytes([10]) + struct.pack("<I", 8 + len(head) + len(tags)) + head + tags
    Path(path).write_bytes(data)


def test_ui_all_swf_filters_and_blends():
    # Every SWF filter type and backdrop blend mode on a synthetic movie (the 1.70 movies place only drop shadows and
    # one overlay star, see --sgfx-check / test_ui_backdrop_blend_modes). Expected colours are Flash's formulas.
    with tempfile.TemporaryDirectory() as tmp:
        swf = Path(tmp) / "filters.swf"
        _synthetic_filter_swf(swf)
        out, px = shot("--ui", "movie", "--movie", swf, "--movie-advance", "2", size="900x400")
    assert "ui filters drawn: 8" in out or re.search(r"ui filters drawn: (\d+)", out), out[-800:]
    assert int(re.search(r"ui filters drawn: (\d+)", out).group(1)) >= 8, out[-800:]
    assert int(re.search(r"ui backdrop blends drawn: (\d+)", out).group(1)) >= 8, out[-800:]
    at = lambda x, y: px[y * 900 + x]
    near = lambda p, q, tol=28: all(abs(a - b) <= tol for a, b in zip(p, q))
    cx = lambda i: 50 + 100 * i
    ref = at(cx(0), 100)
    assert near(ref, (200, 60, 60), 6), ref
    lum = lambda p: sum(p) / 3
    # 1 bevel (inner, lit from the top left): top-left inner edge lighter, bottom-right inner edge darker, centre kept.
    assert lum(at(cx(1) - 22, 78)) > lum(ref) + 30 and lum(at(cx(1) + 22, 122)) < lum(ref) - 30, (at(cx(1) - 22, 78), at(cx(1) + 22, 122))
    assert near(at(cx(1), 100), ref, 10)
    # 2 gradient glow (transparent -> green): green just outside the square, square unchanged.
    g = at(cx(2) + 30, 100)
    assert g[1] > g[0] + 60 and g[1] > g[2] + 60, g
    assert near(at(cx(2), 100), ref, 10)
    # 3 gradient bevel (blue / clear / yellow, inner; the bevel value maps through the gradient): the top-left inner
    # edge (highlight side, ratio > 128) turns yellow, the bottom-right (shadow side, < 128) blue, the centre (128,
    # clear) is kept.
    hl, sd = at(cx(3) - 24, 77), at(cx(3) + 24, 123)
    assert hl[1] > ref[1] + 60 and hl[2] < 100, hl
    assert sd[2] > ref[2] + 60 and sd[0] < ref[0] - 40, sd
    assert near(at(cx(3), 100), ref, 10)
    # 4 convolution, centre tap 2: colours doubled (clamped).
    assert near(at(cx(4), 100), (255, 120, 120)), at(cx(4), 100)
    # 5 colour matrix swapping red and blue.
    assert near(at(cx(5), 100), (60, 60, 200)), at(cx(5), 100)
    # 6 inner glow (yellow): yellowish just inside the edge, centre unchanged.
    e = at(cx(6) - 23, 100)
    assert e[1] > ref[1] + 60, e
    assert near(at(cx(6), 100), ref, 12)
    # 7 knockout drop shadow: the square itself gone (background), its shadow to the bottom right.
    bg = at(5, 5)
    assert near(at(cx(7) - 15, 85), bg, 12) and lum(at(cx(7) + 28, 128)) < lum(bg) - 60, (at(cx(7) - 15, 85), at(cx(7) + 28, 128), bg)
    # 8 inner drop shadow: dark inside the top-left edges (the outside shifted to the bottom right), centre kept.
    assert lum(at(cx(8) - 22, 80)) < lum(ref) - 25 and near(at(cx(8) + 15, 115), ref, 15), (at(cx(8) - 22, 80), at(cx(8) + 15, 115))
    # Row 2: blend modes of (200, 60, 60) over (40, 200, 120).
    expect = [(31, 47, 28), (209, 213, 152), (200, 200, 120), (40, 60, 60), (160, 140, 60), (240, 255, 180), (0, 140, 60),
              (63, 171, 56), (162, 94, 56)]
    assert near(at(450, 220), (40, 200, 120), 6), at(450, 220)  # the field between squares
    for i, want in enumerate(expect):
        got = at(cx(i), 300)
        assert near(got, want, 20), (("multiply", "screen", "lighten", "darken", "difference", "add", "subtract", "overlay",
                                      "hardlight")[i], got, want)


def test_ui_backdrop_blend_modes():
    # SWF blend modes that need the backdrop (multiply / screen / overlay ...) go through the Direct2D Blend effect.
    # multiplay_true's rarity star (tu2.center1.rareA.star2) uses overlay (13): it must be composited and must differ
    # from the same frame drawn source-over (HW_NO_BLEND).
    args = ("--ui", "movie", "--movie", "UI_main.bres#multiplay_true.sgfx", "--movie-show", "tu2", "--movie-call",
            "tu2.gotoAndPlay('start')", "--movie-call", "tu2.center1.rareA.gotoAndStop(2)", "--movie-advance", "60")
    out, on = shot(*args, size="1280x720")
    assert "ui backdrop blends drawn: 1" in out, out[-400:]
    import os
    os.environ["HW_NO_BLEND"] = "1"
    try:
        out2, off = shot(*args, size="1280x720")
    finally:
        del os.environ["HW_NO_BLEND"]
    assert "ui backdrop blends drawn: 0" in out2
    changed = sum(1 for i in range(len(on)) if max(abs(a - b) for a, b in zip(on[i], off[i])) > 16)
    assert changed > 200, changed


def _result_fixture(tmp):
    f = Path(tmp) / "result.json"
    f.write_text('{"winner": "White", "team": "White", "fighters": [{"name": "Player", "team": "White", "level": 3, '
                 '"kills": 7, "deaths": 2, "towers": 1, "player": true}, {"name": "Ryo.", "team": "Black", "level": 2, '
                 '"kills": 2, "deaths": 7, "towers": 0, "player": false}]}', encoding="utf-8")
    return f


def test_ui_result_screen_from_match_result():
    # UI_menu2/result.sgfx from Game::ResultJson. Opens on Total (r0init -> a0 / result1, as the clone), fed by the
    # 16-number setResultInfoTotal (docs/NATIVE_UI_REQUESTS_1_5.md section 3); its "rank / n" uses every participant.
    # Each page lands on its own label (a goto inside a script runs the target frame's actions after the script,
    # so the label frame's stop() holds). Scoreboard (screen mode 2, result2): rows by the movie's own
    # duplicateMovieClip, 146 external images; Enter closes it.
    import os
    with tempfile.TemporaryDirectory() as tmp:
        f = _result_fixture(tmp)
        out, _ = shot("--ui", "result", "--result-file", f, "--movie-advance", "150", "--movie-get", "_currentframe",
                      "--movie-get", "result1", "--movie-get", "result1_2", size="640x360")
        assert "result call r0init()" in out and "movie get _currentframe = 50" in out, out[-1500:]
        assert "movie get result1 = _level0.result1" in out and "movie get result1_2 = undefined" in out, out[-800:]
        assert "result call setPlayerNum(2)" in out, out[-1500:]
        assert re.search(r"result call setResultInfoTotal\(0, 0, 0, 0, 7, 2, 2, 2, 2, 2, 1, 1, 0, 3, ", out), out[-1500:]
        os.environ["HW_RESULT_MODE"] = "2"
        try:
            out, _ = shot("--ui", "result", "--result-file", f, "--movie-advance", "150", "--movie-input", "enter,wait:5",
                      "--movie-get", "result2.plate.PStatus_title.player0.PStatus_list2.text", "--movie-get",
                      "result2.plate.PStatus_title.player0.PStatus_list5.text", "--movie-get",
                          "result2.plate.PStatus_title.player15.PStatus_list2.text", size="640x360")
        finally:
            del os.environ["HW_RESULT_MODE"]
    assert "146 atlases" in out and "as2 0 errors" in out, out[-600:]
    assert "player0.PStatus_list2.text = Player" in out and "player0.PStatus_list5.text = 7" in out, out[-600:]
    assert "player15.PStatus_list2.text = Ryo." in out and "result win (White)" in out and "result closed" in out


def test_ui_end_to_end_skirmish_flow_sseab():
    # The same original-screen flow on the second milestone map: title -> Main Menu -> Play -> Single Player ->
    # Skirmish -> Normal -> stage list (left column sligA 0, sdarA 1, sseaA 2; right column sligB 6, sdarB 7, sseaB 8):
    # Down, Down, Right selects sseaB -> local match (simulated 900 s; the tutorial prompt is not shown for sseaB) ->
    # result -> stage list.
    keys = ("wait:45,enter,wait:90,enter,wait:60,down,wait:10,enter,wait:60,down,wait:10,enter,wait:60,right,wait:10,"
            "enter,wait:60,down,wait:10,enter,wait:60,down,wait:10,down,wait:10,right,wait:10,enter")  # no tutorial prompt
    with tempfile.TemporaryDirectory(dir=ROOT / "work") as tmp:
        rel = Path(tmp).relative_to(ROOT).as_posix()
        r = subprocess.run([str(EXE), "--ui", "flow", "--size", "640x360", "--movie-input", keys, "--flow-match-args",
                            f"--countdown 0 --test-match 900 --size 160x120 --screenshot {rel}/match.bmp",
                            "--flow-result-args", f"--movie-advance 150 --movie-input enter,wait:5 --size 640x360 "
                            f"--screenshot {rel}/result.bmp", "--flow-return-shot", f"{rel}/return.bmp"],
                           capture_output=True, text=True, timeout=900, cwd=ROOT)
        out = r.stdout
        assert r.returncode == 0, out[-1500:] + r.stderr
        for name in ("match.bmp", "result.bmp", "return.bmp"):
            assert (Path(tmp) / name).stat().st_size > 1000, name
    assert "ui select commenu stage 8 sseaB" in out and "--bot-class profiles" in out, out[-2000:]
    assert "ui launch skirmish sseaB" in out and "ui match ended (exit 0)" in out, out[-1500:]
    assert "result written:" in out and "result call r0init()" in out and "result closed" in out, out[-1500:]
    assert "ui result screen ended (exit 0)" in out and "ui back to commenu" in out, out[-1500:]
    assert out.count("ui launch skirmish") == 1, out[-2500:]


def test_ui_end_to_end_skirmish_flow():
    # Windowed, original screens only: title -> Main Menu -> Play -> Single Player -> Skirmish -> Normal -> 7th
    # stage -> local match (child process, simulated 900 s) -> original result screen (child) -> back to the stage
    # list. Screenshots of the result and the returned menu are written.
    keys = ("wait:45,enter,wait:90,enter,wait:60,down,wait:10,enter,wait:60,down,wait:10,enter,wait:60,right,wait:10,"
            "enter,wait:60,down,wait:10,enter,wait:60,right,wait:10,enter")  # Right, Enter: No to the tutorial prompt
    with tempfile.TemporaryDirectory(dir=ROOT / "work") as tmp:
        rel = Path(tmp).relative_to(ROOT).as_posix()
        r = subprocess.run([str(EXE), "--ui", "flow", "--size", "640x360", "--movie-input", keys, "--flow-match-args",
                            f"--countdown 0 --test-match 900 --size 160x120 --screenshot {rel}/match.bmp",
                            "--flow-result-args", f"--movie-advance 150 --movie-input enter,wait:5 --size 640x360 "
                            f"--screenshot {rel}/result.bmp", "--flow-return-shot", f"{rel}/return.bmp"],
                           capture_output=True, text=True, timeout=900, cwd=ROOT)
        out = r.stdout
        assert r.returncode == 0, out[-1500:] + r.stderr
        for name in ("match.bmp", "result.bmp", "return.bmp"):
            assert (Path(tmp) / name).stat().st_size > 1000, name
        from PIL import Image
        ret = list(Image.open(Path(tmp) / "return.bmp").convert("RGB").resize((1280, 720)).getdata())
    # Against the original's own run (Happy Clone, 2026-11-02, v3_return.png: Snowman played, back on the list):
    # the stage list is back with the cursor reset to the first stage (Rainbow), button labels and highlight alike.
    tail = out[out.index("ui back to commenu"):]
    assert re.search(r"^ui select commenu stage 0 sligA", tail, re.M), tail[:800]
    clone = _clone_px("v3_return.png")
    for x, y in ((236, 206), (553, 206), (236, 507), (553, 447)):  # Rainbow (selected), Snowman, Ketchup, Big Bird
        box = (x - 130, y - 20, x + 130, y + 20)
        score = _iou(_white_mask(ret, box), _white_mask(clone, box))
        assert score > 0.15, ((x, y), score)
    lit = lambda px: sum(1 for yy in range(214, 226) for xx in range(110, 380)
                         if px[yy * 1280 + xx][0] > 200 and 80 < px[yy * 1280 + xx][1] < 170 and px[yy * 1280 + xx][2] < 80)
    assert lit(ret) > 300 and lit(clone) > 300, (lit(ret), lit(clone))  # orange selection bar under Rainbow
    # The backdrop is the played stage's theme scene (Snowman sligB -> lightB), as the clone's: the strips beside the
    # stage panel match closely (measured about 6-10 mean abs error at 1280x720; the castle scene is far off).
    assert "menu backdrop: UI_menu_bg scene 2 (lightB)" in tail, tail[:1500]
    side = lambda px, x0, x1: sum(abs(px[y * 1280 + x][k] - clone[y * 1280 + x][k]) for y in range(100, 580, 4)
                                  for x in range(x0, x1, 2) for k in range(3)) / (120 * ((x1 - x0) // 2) * 3)
    assert side(ret, 0, 60) < 20 and side(ret, 1225, 1279) < 20, (side(ret, 0, 60), side(ret, 1225, 1279))
    assert "--allies 14 --opponents 15" in out, out[-2000:]  # 15 a side, as the clone's skirmish
    assert re.findall(r"^ui open (\w+)", out, re.M) == ["title", "mainWif", "gamePlay", "singlemode", "comlevel",
                                                        "commenu"], out[-2000:]
    assert "ui launch skirmish sligB" in out and "ui match ended (exit 0)" in out, out[-1500:]
    assert "result written:" in out and "result call r0init()" in out and "result closed" in out, out[-1500:]
    assert "ui result screen ended (exit 0)" in out and "ui back to commenu" in out, out[-1500:]
    # Input regression: the scripted keys play once (the live window's driver only), so returning from the result
    # screen does not relaunch the stage (it did when the script was also replayed at startup).
    assert out.count("ui launch skirmish") == 1 and out.count("ui back to commenu") == 1, out[-2500:]
    assert "ui returned screenshot" in out, out[-1500:]


def test_ui_controller_contract():
    # Native menu-controller bridge (src/runtime/ui_controller.*) against a mock movie: setupMenu / setupTitle /
    # setupStageSelect / setupTagSelect, button/list/help calls, the title-string branch and the SceneModeState
    # 2000.0 sentinel + five-case table (recovered by Codex, docs/UI_CONTROLLER_RECOVERY.md; corrections in
    # docs/UI_REBUILD.md). Checks call order, GFx value types, values and state writes.
    r = run("--test-ui-controller")
    assert r.returncode == 0 and "FAIL" not in r.stdout, r.stdout + r.stderr
    m = re.search(r"ui-controller: (\d+)/(\d+) checks pass", r.stdout)
    assert m and m.group(1) == m.group(2) and int(m.group(2)) >= 30, r.stdout


def main():
    # Optional arguments: substrings selecting tests by name (e.g. "tutorial", "hud"); default every test.
    # "--part K/N" runs the K-th of N equal slices of the test list (batches for long full-suite runs).
    failures = 0
    args, part = sys.argv[1:], None
    if "--part" in args:
        i = args.index("--part")
        part = tuple(int(x) for x in args[i + 1].split("/"))
        args = args[:i] + args[i + 2:]
    tests = [(k, v) for k, v in globals().items() if k.startswith("test_") and (not args or any(a in k for a in args))]
    if part:
        k, n = part
        tests = tests[(k - 1) * len(tests) // n:k * len(tests) // n]
    for name, fn in tests:
        try:
            fn()
            print(f"PASS {name}", flush=True)
        except Exception as e:  # report all tests
            failures += 1
            print(f"FAIL {name}: {type(e).__name__}: {e}", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
