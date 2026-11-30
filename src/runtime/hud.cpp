#include "hud.h"

#include <functional>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "sgfx_player.h"

namespace hw {

namespace {
constexpr float kCap = 250;  // gauge display cap (not a gameplay limit)
}  // namespace

As2Value OriginalHud::Clip(const std::string& path) const {
    As2Value v = As2Value::Obj(vm_.ClipObject(player_.Root()));
    for (size_t pos = 0; pos <= path.size();) {
        const size_t dot = path.find('.', pos);
        v = vm_.Get(v, path.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos));
        if (!v.IsObject()) return As2Value{};
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    return v;
}

void OriginalHud::SetNum(const std::string& path, const char* prop, double v) {
    const As2Value c = Clip(path);
    if (c.IsObject()) vm_.Set(c, prop, As2Value::Num(v));
}

void OriginalHud::SetText(const std::string& path, const std::string& text) {
    const As2Value c = Clip(path);
    if (c.IsObject()) vm_.Set(c, "text", As2Value::Str(text));
}

void OriginalHud::Show(const std::string& path, bool on) {
    const As2Value c = Clip(path);
    if (c.IsObject()) vm_.Set(c, "_visible", As2Value::Bool(on));
}

void OriginalHud::Frame(const std::string& path, int frame0, bool play) {
    const As2Value c = Clip(path);
    if (c.IsObject()) vm_.CallMethod(c, play ? "gotoAndPlay" : "gotoAndStop", {As2Value::Num(frame0 + 1)});
}

// The movie's own lifecycle functions (initialize -> initHUD + initOverlay hide overlays, stop the help / minimap /
// skill-cursor timelines), then the base and HUD shown. The native phase order is not recovered (INFERRED order).
void OriginalHud::Start() {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    vm_.CallMethod(root, "initialize", {});
    vm_.CallMethod(root, "setVisibleBase", {As2Value::Bool(true)});
    vm_.CallMethod(root, "setVisibleHUD", {As2Value::Bool(true)});
    vm_.CallMethod(root, "setConnectingPad", {As2Value::Bool(false)});  // keyboard glyphs (mouse skill panel)
    // OURS (labelled): show only widgets whose native drive is recovered. The overlay layer (result banner, mission
    // and event texts, debug fields) and these HUD widgets would otherwise show their authoring placeholders: the
    // skill panels (grid drive open: availability / cooldown), the message log (formatting open), campaign / cannon /
    // king / hero / help widgets (other modes), and the minimap's own icons (the world->map bridge is open; our
    // minimap is drawn instead).
    vm_.CallMethod(root, "setVisibleOverlay", {As2Value::Bool(false)});
    for (const char* hide : {"Overlay", "SAspectLine", "HUD.HPMPSet.Status", "HUD.SkillSet", "HUD.campaign", "HUD.canon",
                             "HUD.king", "HUD.HelpTxt", "HUD.hero", "HUD.Nvoice"})
        Show(hide, false);
    // Every overlay child starts hidden, so making the layer visible (battle-start banner, key help prompt) shows only
    // what is switched on explicitly; before, the placeholders leaked whenever the layer was shown.
    for (const char* c : {"hero", "Nvoice", "reaction2", "chat", "reaction", "KeyHelpSet", "keyhelp2", "campaign",
                          "ItemGSet2", "demo_key", "gacya", "gacya_pollux"})
        Show(std::string("Overlay.") + c, false);
    for (const char* b : {"BStart", "CastleCount", "Even", "GreatSet", "Inferior", "InferiorL", "Lag", "LostSet",
                          "PreLoseSet", "PreWonSet", "Result", "SuddLoseSet", "SuddWonSet", "SuddenSet", "Superior",
                          "SuperiorL", "TagSet", "TimeLoseSet", "TimeWonSet", "WonSet", "campaign", "campaign_start", "coop",
                          "coopEnd", "coopStart1", "coopStart2", "goal", "StartSet"})
        Show(std::string("Overlay.bannerSet.") + b, false);
    Show("HUD.HPMPSet", true);
    // The max-increase flashes rest hidden: their frame 1 draws a glow on the HP bar and an outlined bar under AP,
    // which the Revival HUD does not show at rest (work/claude/goal/clone/v3_match_*.png; INFERRED rest state).
    Show("HUD.HPMPSet.LVGauge.flash1", false);  // EXP flash roots start hidden (BD08D3, RECOVERED): the plain ring
    Show("HUD.HPMPSet.LVGauge.flash", false);
    Show("HUD.HPMPSet.flash_HP", false);
    Show("HUD.HPMPSet.flash_AP", false);
    Show("HUD.MapSet", true);
    Show("HUD.SkillSet_mouse", true);  // keyboard / mouse control (setConnectingPad(false)); the pad view stays hidden
    Frame("HUD.MessageLogSet", 0, false);  // frame 1: default (2: campaign) (BD38D0)
    // The level numeral rests on its first frame (white "1" with a dark outline, as Revival's HUD at match start,
    // work/claude/goal/clone/rv_s4.png); its timeline is the level-up flash, played from Update on a level change.
    // Left running, it stopped mid-flash (brown numeral).
    Frame("HUD.HPMPSet.Lv", 0, false);
    SetLog("");
    if (const char* root = std::getenv("HW_HUD_TREE")) {  // debug: print a clip subtree (names, kind, frames, text)
        std::function<void(const SgfxInstance&, int)> dump = [&](const SgfxInstance& c, int depth) {
            std::string text;
            for (wchar_t ch : c.text) text += ch < 128 ? char(ch) : '?';
            const char* kind = c.kind == SgfxInstance::Kind::Sprite ? "sprite" : c.kind == SgfxInstance::Kind::Text ? "text"
                             : c.kind == SgfxInstance::Kind::Shape ? "shape" : "other";
            std::printf("hud-tree: %*s%s [%s, %d frames, %s]%s%s\n", depth * 2, "", c.name.empty() ? "-" : c.name.c_str(), kind,
                        c.TotalFrames(), c.visible ? "visible" : "hidden", text.empty() ? "" : " text: ", text.substr(0, 60).c_str());
            if (depth < 6)
                for (const auto& [d, child] : c.children) dump(*child, depth + 1);
        };
        if (const SgfxInstance* c = player_.Find(root)) dump(*c, 0);
        else std::printf("hud-tree: %s not found\n", root);
    }
    if (const char* list = std::getenv("HW_HUD_GOTO")) {  // debug: "path=frame0,..." stops clips on frames (study)
        std::string s(list);
        for (size_t p = 0; p <= s.size();) {
            const size_t q = std::min(s.find(',', p), s.size());
            const std::string item = s.substr(p, q - p);
            const size_t eq = item.find('=');
            if (eq != std::string::npos) Frame(item.substr(0, eq), std::stoi(item.substr(eq + 1)), false);
            p = q + 1;
        }
    }
    if (const char* list = std::getenv("HW_HUD_HIDE")) {  // debug: comma-separated clip paths to hide (layout study)
        std::string s(list);
        for (size_t p = 0; p <= s.size();) {
            const size_t q = std::min(s.find(',', p), s.size());
            if (q > p) Show(s.substr(p, q - p), false);
            p = q + 1;
        }
    }
}

void OriginalHud::BattleStart() {
    static const char* const kOverlay[] = {"ItemGSet2", "KeyHelpSet", "Nvoice", "campaign", "chat", "demo_key", "gacya",
                                           "gacya_pollux", "hero", "keyhelp2", "reaction", "reaction2"};
    static const char* const kBanners[] = {"BStart", "CastleCount", "Even", "GreatSet", "Inferior", "InferiorL", "Lag",
                                           "LostSet", "PreLoseSet", "PreWonSet", "Result", "SuddLoseSet", "SuddWonSet",
                                           "SuddenSet", "Superior", "SuperiorL", "TagSet", "TimeLoseSet", "TimeWonSet",
                                           "WonSet", "campaign", "campaign_start", "coop", "coopEnd", "coopStart1",
                                           "coopStart2", "goal"};
    Show("Overlay", true);
    for (const char* n : kOverlay) Show(std::string("Overlay.") + n, false);
    Show("Overlay.bannerSet", true);
    for (const char* n : kBanners) Show(std::string("Overlay.bannerSet.") + n, false);
    Show("Overlay.bannerSet.StartSet", true);
    // The banner's two text lines carry authoring placeholders (a special-match "Save the SANTA" text). The native
    // descriptor fills them from TXEVM00010 (Codex BBB730), which has no entry in the shipped dictionaries: empty
    // for an ordinary battle start (INFERRED from the missing key).
    for (const char* t : {"BStartfont1.font1", "BStartfont1.font2", "BStartfont2.font1", "BStartfont2.font2"})
        SetText(std::string("Overlay.bannerSet.StartSet.") + t, "");
    Frame("Overlay.bannerSet.StartSet", 0, true);
    bannerOn_ = true;
    bannerLastFrame_ = 0;
    std::printf("hud: battle-start banner (Overlay.bannerSet.StartSet)\n");
}

void OriginalHud::SetLog(const std::string& text) {
    Show("HUD.MessageLogSet", true);
    SetText("HUD.MessageLogSet.Text", text);
}

void OriginalHud::Update(const HudValues& v, float dt) {
    if (bannerOn_) {
        // The banner's timeline plays the swords, "Go!" and its exit, then stops (frame 152 of 165); it also holds
        // briefly mid-way (frame 41) before resuming. Finished when it stops at its end or runs past it; the overlay
        // hides again (INFERRED: the native hide after the display is not recovered).
        const double f = vm_.ToNumber(vm_.Get(Clip("Overlay.bannerSet.StartSet"), "_currentframe"));
        if (std::getenv("HW_BANNER_TRACE")) std::printf("hud: banner frame %.0f\n", f);
        const bool stopped = f >= 150 && f == bannerLastFrame_;
        bannerLastFrame_ = f;
        if (f >= 165 || stopped) {
            Frame("Overlay.bannerSet.StartSet", 0, false);
            Show("Overlay.bannerSet.StartSet", false);
            if (lastPrompt_.empty()) Show("Overlay", false);  // a key help prompt keeps the layer up
            bannerOn_ = false;
            std::printf("hud: battle-start banner done\n");
        }
    }
    const std::string hpmp = "HUD.HPMPSet.";
    // HPMP container: shown while alive (the native gate also checks two snapshot flags whose meanings are open).
    Show("HUD.HPMPSet", v.alive);
    // Fill: X scale = min(raw current, 250), no lower clamp in the native setter.
    SetNum(hpmp + "HPGauge", "_xscale", std::min(v.hp, kCap));
    SetNum(hpmp + "MPGauge", "_xscale", std::min(v.ap, kCap));
    // Maximum geometry (only when the maximum changes).
    for (int k = 0; k < 2; ++k)
        if (flashLeft_[k] > 0 && (flashLeft_[k] -= dt) <= 0) Show(hpmp + (k ? "flash_AP" : "flash_HP"), false);
    auto geometry = [&](float max, float& last, const char* back, const char* flash) {
        if (max == last) return;
        const float shown = std::min(max, kCap);
        SetNum(hpmp + back, "_xscale", (8.5f * shown - 40) / 8.1f);
        const As2Value f = Clip(hpmp + flash);
        if (f.IsObject()) vm_.CallMethod(f, "setXScale", {As2Value::Num((8.5f * shown + 50) / 9)});
        if (last >= 0 && max > last) {  // max increase: flash frames 1-60 (BD0590), shown for those 60 frames (2 s)
            Show(hpmp + flash, true);
            Frame(hpmp + flash, 0, true);
            flashLeft_[flash[6] == 'A'] = 2.0f;
        }
        last = max;
    };
    geometry(v.hpMax, lastHpMax_, "HPGageB", "flash_HP");
    geometry(v.apMax, lastApMax_, "MPGageB", "flash_AP");
    // HP damage trail (BCFEA0): snaps up to the fill; on a decrease waits until 0.5 s has accumulated, then drops
    // 0.25 per update (not scaled by dt, as in the original).
    const float hpShown = std::min(v.hp, std::min(v.hpMax, kCap));
    if (trail_ < 0 || hpShown >= trail_) {
        trail_ = hpShown, trailWait_ = 0;
    } else if (trailWait_ >= 0.5f) {
        trail_ = std::max(hpShown, trail_ - 0.25f);
    } else {
        trailWait_ += dt;
    }
    SetNum(hpmp + "HPDamage", "_xscale", trail_);
    // EXP progress (BD0B70): level 1 E/T2; 2..4 (E-TL)/(TL+1-TL) capped at 1; >= 5 full, LVgauge_max shown instead.
    float progress = 1;
    if (v.level <= 1) progress = v.levelExp[2] > 0 ? v.exp / v.levelExp[2] : 0;
    else if (v.level < 5) {
        const float span = v.levelExp[v.level + 1] - v.levelExp[v.level];
        progress = span > 0 ? (v.exp - v.levelExp[v.level]) / span : 0;
    }
    progress = std::clamp(progress, 0.0f, 1.0f);
    Show(hpmp + "LVGauge", v.level < 5);
    Show(hpmp + "LVgauge_max", v.level >= 5);
    // Range 0-60 selected as trunc(60 * progress) (C0ADA0); the wrapper subtracts one before the timeline
    // (F2DF40), so 1-based frame trunc(60p), clamped to 1 at zero (boundary not recovered: INFERRED).
    if (v.level < 5) Frame(hpmp + "LVGauge", std::max(1, int(60 * progress)) - 1, false);
    // EXP flashes (RECOVERED, docs/NATIVE_FOLLOWUP_2026-11-15.md section 6): the coloured roots LVGauge.flash1
    // (+A18) and LVGauge.flash (+1428) start hidden (BD08D3, set in Start); BD0C80 shows flash1 when progress
    // changes, flash as well when progress > 0.5, and restarts their timelines. The first update only records the
    // baseline. The roots stay shown after their timelines end (whether native hides them again is not traced).
    if (v.level < 5 && lastProgress_ >= 0 && progress != lastProgress_) {
        Show(hpmp + "LVGauge.flash1", true);
        Frame(hpmp + "LVGauge.flash1", 0, true);
        if (progress > 0.5f) {
            Show(hpmp + "LVGauge.flash", true);
            Frame(hpmp + "LVGauge.flash", 0, true);
        }
    }
    lastProgress_ = progress;
    // Zero boundary: with the flash roots hidden, frame 1 still draws a thin fill arc where Revival shows the plain
    // grey ring at Lv1 with no EXP (OBSERVED, work/claude/goal/clone/rv_s4.png). The wrapper's frame for
    // trunc(60 * progress) = 0 is not recovered, so the fill is hidden there. INFERRED.
    if (v.level < 5 && int(60 * progress) == 0) Show(hpmp + "LVGauge", false);
    // Level text on change; the level-up effect when it changes to a level other than 1.
    if (v.level != lastLevel_) {
        SetText(hpmp + "Lv.Lv_core.LVtext", std::to_string(v.level));
        if (lastLevel_ >= 0 && v.level != 1) Frame(hpmp + "Lv", 0, true);
        lastLevel_ = v.level;
    }
    // Key help prompt (Overlay.keyhelp2: textfield = the key "[ E ]", keyhelp.keyhelp_text = the action). OBSERVED
    // in Revival: "[ E ]" with the action text below, centred over the player (work/claude/goal/clone/rv_s7.png).
    // The native driver is not recovered: shown while a prompt applies, hidden when it ends (rebuild policy).
    // (HUD.HelpTxt is the side help panel, not this prompt.)
    {
        const std::string prompt = v.promptText.empty() ? "" : v.promptKey + "|" + v.promptText;
        if (prompt != lastPrompt_) {
            lastPrompt_ = prompt;
            if (!prompt.empty()) Show("Overlay", true);
            Show("Overlay.keyhelp2", !prompt.empty());
            if (!prompt.empty()) {
                SetText("Overlay.keyhelp2.textfield", "[ " + v.promptKey + " ]");
                SetText("Overlay.keyhelp2.keyhelp.keyhelp_text", v.promptText);
                // MEASURED APPROXIMATION of Revival's placement (rv_s7.png at 1280x720: key line y ~312, action line
                // y ~357, both centred): the authored layout puts the action above the key and lower on screen.
                SetNum("Overlay.keyhelp2", "_y", -106.4);
                SetNum("Overlay.keyhelp2.keyhelp", "_y", 82);
                // The authored field is right-aligned across the screen width; Revival shows the action centred under
                // the key (OBSERVED, rv_s7.png), so the driver centres it (native format call not recovered).
                if (const As2Value t = Clip("Overlay.keyhelp2.keyhelp.keyhelp_text"); t.IsObject()) {
                    As2Value fmt = As2Value::Obj(vm_.NewObject());
                    vm_.Set(fmt, "align", As2Value::Str("center"));
                    vm_.CallMethod(t, "setTextFormat", {fmt});
                }
                std::printf("hud: key help [%s] %s\n", v.promptKey.c_str(), v.promptText.c_str());
                if (std::getenv("HW_HUD_TREE")) {  // debug: authored geometry of the prompt parts
                    for (const char* p : {"Overlay.keyhelp2", "Overlay.keyhelp2.textfield", "Overlay.keyhelp2.keyhelp",
                                          "Overlay.keyhelp2.keyhelp.keyhelp_text"}) {
                        const As2Value c = Clip(p);
                        if (!c.IsObject()) continue;
                        std::printf("hud-geom: %s x %.1f y %.1f w %.1f h %.1f align %s\n", p, vm_.ToNumber(vm_.Get(c, "_x")),
                                    vm_.ToNumber(vm_.Get(c, "_y")), vm_.ToNumber(vm_.Get(c, "_width")),
                                    vm_.ToNumber(vm_.Get(c, "_height")), vm_.ToString(vm_.Get(c, "autoSize")).c_str());
                    }
                }
            }
        }
    }
    // Game set banner: Overlay.bannerSet.WonSet / LostSet with their authored texts ("Your Team Won!!" /
    // "Your Team Lost..."), played once when the match ends. Which set the native picks for time-up wins / losses
    // (TimeWonSet / TimeLoseSet have empty text fields) and for draws is not recovered: those use Won / Lost / none
    // (rebuild policy).
    if (v.result != lastResult_) {
        lastResult_ = v.result;
        const char* set = v.result == 1 ? "WonSet" : v.result == 2 ? "LostSet" : nullptr;
        if (set) {
            Show("Overlay", true);
            Show("Overlay.bannerSet", true);
            Show(std::string("Overlay.bannerSet.") + set, true);
            Frame(std::string("Overlay.bannerSet.") + set, 0, true);
            Show("Overlay.keyhelp2", false);
            std::printf("hud: game set banner %s\n", set);
        }
    }
    Timer(v.seconds, dt);
    Skills(v);
    // North marker on the map ring: mapI_directionSet frames 1..60 go clockwise in 6 degree steps from the top
    // (rendered: 1 top, 16 right, 31 bottom, 46 left); map_iconset holds only this marker.
    {
        const float deg = v.mapAngle * 57.29578f;
        const int frame = ((int(std::lround(deg / 6.0f)) % 60) + 60) % 60;
        Frame("HUD.MapSet.map_iconset.mapI_directionSet", frame, false);
    }
    // The player arrow at the map centre (the map is centred on the player) and the tower strip: map_monuCore1..10
    // frames 1 black (unbuilt), 2 blue (own team), 3 red (other team), 4 empty (no tower), rendered and read.
    Map(v);
    for (int i = 0; i < 10; ++i) {
        const int state = i < int(v.towers.size()) ? v.towers[size_t(i)] : -1;
        Frame("HUD.MapSet.map_monuset.map_monuCore.map_monuCore" + std::to_string(i + 1), state < 0 ? 3 : state, false);
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "hp %.0f/%.0f trail %.2f ap %.0f/%.0f lv %d exp %.0f (%.2f) time %d state %d",
                  v.hp, v.hpMax, trail_, v.ap, v.apMax, v.level, v.exp, progress, v.seconds, lastTimerState_);
    log = buf;
    for (int c = 0; c < 3; ++c) {
        log += c ? " |" : " skills";
        for (int i = 0; i < 3; ++i)
            if (!v.skill[c][i].empty()) {
                std::snprintf(buf, sizeof(buf), " %s#%d(%.2f)", v.skill[c][i].c_str(), IconFrame(v.skill[c][i]), v.ready[c][i]);
                log += buf;
            }
    }
}

// Icon frames of skill_icon_core1 / core2: the native skill-kind -> frame table (Codex, native_gap_recovery_20261108
// output/skill_icons.json: lookup at C02C65 over the table at RVA 13E4C78, the frame column proved by its consumer;
// fallback frame 1, the empty slot). Smash 2 / Stone 6 also match the Happy Clone capture (v3_match_06).
int OriginalHud::IconFrame(const std::string& skill) {
    static const std::pair<const char*, int> kFrames[] = {
        {"Smash", 2},
        {"Rush", 5},
        {"SpinningBlade", 3},
        {"ChargeAttack", 4},
        {"Rocketman", 8},
        {"Stone", 6},
        {"Roar", 7},
        {"SuperGuard", 9},
        {"Encourage", 26},
        {"Phalanx", 27},
        {"Charge", 28},
        {"EnchantFire", 18},
        {"EnchantLightning", 19},
        {"EnchantWind", 20},
        {"EnchantIce", 21},
        {"LightningStrike", 23},
        {"PillarBomb", 22},
        {"WindTrap", 24},
        {"Blizzard", 17},
        {"MeteorStorm", 34},
        {"LightningArrows", 32},
        {"Tornado", 33},
        {"Healing", 10},
        {"Dispel", 11},
        {"Reincarnation", 12},
        {"Sanctuary", 13},
        {"Construct", 16},
        {"RunThrough", 14},
        {"ArmorPlate", 15},
        {"Wall", 25},
        {"SacredSong", 29},
        {"Transport", 30},
        {"HappyMiracle", 31},
        {"DoubleSpinning", 37},
        {"WeaponThrow", 36},
        {"Fury", 35},
        {"RocketArmy", 38},
        {"WindWarp", 39},
        {"Capture", 40},
        {"Cyclone", 41},
        {"CycloneSield", 42},
        {"Repair", 45},
        {"RemoteBomb", 47},
        {"Update", 43},
        {"CrashWork", 46},
        {"UltimateWeapon", 44},
        {"RobotActionA", 48},
        {"RobotActionB", 50},
        {"RobotActionY", 49}};
    for (const auto& [name, frame] : kFrames)
        if (skill == name) return frame;
    return 1;
}

int OriginalHud::IconFrameByKind(const std::string& kind) {
    static const std::pair<const char*, int> kFrames[] = {
        {"SKILL_W_SMASH", 2},
        {"SKILL_W_RUSH", 5},
        {"SKILL_W_SPINNING_BLADE", 3},
        {"SKILL_W_CHARGE_ATTACK", 4},
        {"SKILL_W_ROCKETMAN", 8},
        {"SKILL_W_STONE", 6},
        {"SKILL_W_ROAR", 7},
        {"SKILL_W_SUPER_GUARD", 9},
        {"SKILL_TEAM_W_CHEER", 26},
        {"SKILL_TEAM_W_PHALANX", 27},
        {"SKILL_TEAM_W_CHARGE", 28},
        {"SKILL_M_ENCHANT_FIRE", 18},
        {"SKILL_M_ENCHANT_LIGHTNING", 19},
        {"SKILL_M_ENCHANT_WIND", 20},
        {"SKILL_M_ENCHANT_ICE", 21},
        {"SKILL_M_LIGHTNING_STRIKE", 23},
        {"SKILL_M_PILLAR_BOMB", 22},
        {"SKILL_M_WIND_TRAP", 24},
        {"SKILL_M_BLIZZARD", 17},
        {"SKILL_TEAM_M_METEOR_STORM", 34},
        {"SKILL_TEAM_M_LIGHTNING_ARROWS", 32},
        {"SKILL_TEAM_M_TORNADO", 33},
        {"SKILL_C_HEALING", 10},
        {"SKILL_C_DISPEL", 11},
        {"SKILL_C_REINCARNATION", 12},
        {"SKILL_C_SANCTUARY", 13},
        {"SKILL_C_CONSTRUCT", 16},
        {"SKILL_C_RUN_THROUGH", 14},
        {"SKILL_C_ARMOR_PLATE", 15},
        {"SKILL_C_WALL", 25},
        {"SKILL_TEAM_C_SACRED_SONG", 29},
        {"SKILL_TEAM_C_TRANSPORT", 30},
        {"SKILL_TEAM_C_HAPPY_MIRACLE", 31},
        {"SKILL_B_DOUBLE_SPINNING", 37},
        {"SKILL_B_WEAPON_THROW", 36},
        {"SKILL_B_FURY", 35},
        {"SKILL_TEAM_B_ROCKETARMY", 38},
        {"SKILL_S_WIND_WARP", 39},
        {"SKILL_S_CAPTURE", 40},
        {"SKILL_S_CYCLONE", 41},
        {"SKILL_TEAM_S_CYCLONE_SHIELD", 42},
        {"SKILL_E_REPAIR", 45},
        {"SKILL_E_REMOTE_BOMB", 47},
        {"SKILL_E_UPDATE", 43},
        {"SKILL_E_CRASH_WORK", 46},
        {"SKILL_TEAM_E_ULTIMATE_WEAPON", 44},
        {"SKILL_ROBOT_ACTION_A", 48},
        {"SKILL_ROBOT_ACTION_B", 50},
        {"SKILL_ROBOT_ACTION_Y", 49}};
    for (const auto& [k, frame] : kFrames)
        if (kind == k) return frame;
    return 1;
}

void OriginalHud::SetRoulette(std::map<std::string, std::vector<std::string>> slots, int rollFrames, int rollRand,
                              int slowdown, float speedMax, float speedMin) {
    rouletteSlots_ = std::move(slots);
    rollFrames_ = rollFrames, rollRand_ = rollRand, slowdown_ = slowdown, speedMax_ = speedMax, speedMin_ = speedMin;
}

// Skill panels (C05250 / C016D0 steady state), mouse view. Rows by the native selector mapping 0 -> 2, 1 -> 1,
// 2 -> 0 (C02730): A in skill3_* (left group, as the clone shows Smash), B in skill2_*, team in skill1_* (right);
// columns in learned order. Icon layers core1 / core2 on the skill's frame; masks
// skill_icon_mask / mask2 X scale 100, Y scale 100 at either endpoint (r <= 0 or r >= 1), otherwise 100 * r.
// The learning roulette / post-learning flash (C02120 states 1 / 2) and the selection cursor drive are not done
// (the authored cursor sits on A1, the default selection).
void OriginalHud::Skills(const HudValues& v) {
    const float dt = 1.0f / 60;  // HUD updates run at the frame rate (60 fps assumed for the roulette clock)
    struct SeenGuard {
        bool& seen;
        ~SeenGuard() { seen = true; }
    } guard{skillsSeen_};
    // The mouse view has one cursor, skill_skillcursorset.skill_skillcursor_1Set, labels "1".."9" = the nine cells
    // left to right (frames between tween to the next cell). The movie's initSkillSet stops only the pad view's
    // cursors, so this one would cycle: held on the selected A skill's label (cells 1-3; the clone shows A1 by
    // default). Which category the mouse view's cursor follows is OURS (selected-slot controls are open). Applied
    // every update: cells are re-created while the panel animates in, so change-only writes would be lost.
    const As2Value cursor = Clip("HUD.SkillSet_mouse.skill_skillcursorset.skill_skillcursor_1Set");
    if (cursor.IsObject())
        vm_.CallMethod(cursor, "gotoAndStop", {As2Value::Str(std::to_string(std::clamp(v.selected[0], 0, 2) + 1))});
    if (cursor.IsObject() && std::getenv("HW_HUD_CURSOR"))
        std::printf("hud cursor frame %s x %s\n", vm_.ToString(vm_.Get(cursor, "_currentframe")).c_str(), vm_.ToString(vm_.Get(cursor, "_x")).c_str());
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 3; ++i) {
            const std::string cell = "HUD.SkillSet_mouse.skill" + std::to_string(3 - c) + "_" + std::to_string(i + 1) + ".";
            Spin& sp = spin_[c][i];
            if (skillsSeen_ && !v.skill[c][i].empty() && v.skill[c][i] != lastSkill_[c][i]) {
                // A skill learned in the match: the roulette over the slot's items ("Warrior" + category + column;
                // native C02730 key, category 0 A / 1 B / 2 team), rolling rollFrames + rand(rollRand) frames, the last
                // `slowdown` decelerating from speedMax to speedMin items per second (unit INFERRED), then the
                // learned icon and the cell's own post-learning flash (C03BB0: cell timeline frames 2-15).
                std::string key = v.cls;
                if (!key.empty()) key[0] = char(std::toupper(static_cast<unsigned char>(key[0])));
                key += std::to_string(c) + std::to_string(i);
                static const std::map<std::string, char> kLetter = {{"warrior", 'W'}, {"mage", 'M'}, {"cleric", 'C'},
                                                                    {"berserker", 'B'}, {"sylph", 'S'}, {"engineer", 'E'}};
                sp = Spin{};
                const auto it = rouletteSlots_.find(key);
                const auto letter = kLetter.find(v.cls);
                if (it != rouletteSlots_.end() && letter != kLetter.end())
                    for (const std::string& item : it->second) {
                        const std::string mid = std::string(1, letter->second) + "_" + item;
                        int f = IconFrameByKind(std::string(c == 2 ? "SKILL_TEAM_" : "SKILL_") + mid);
                        sp.frames.push_back(f);
                    }
                if (!sp.frames.empty()) {
                    rouletteSeed_ = rouletteSeed_ * 1103515245u + 12345u;
                    sp.active = true;
                    sp.total = float(rollFrames_ + int((rouletteSeed_ >> 16) % unsigned(rollRand_ + 1))) / 60.0f;
                    sp.target = IconFrame(v.skill[c][i]);
                    std::printf("hud roulette: %s cell %d_%d, %zu items, %.2f s\n", key.c_str(), 3 - c, i + 1, sp.frames.size(), sp.total);
                }
            }
            lastSkill_[c][i] = v.skill[c][i];
            if (sp.active) {
                sp.t += dt;
                const float slowStart = sp.total - slowdown_ / 60.0f;
                const float speed = sp.t < slowStart ? speedMax_
                                    : speedMax_ + (speedMin_ - speedMax_) * std::min(1.0f, (sp.t - slowStart) / std::max(0.001f, sp.total - slowStart));
                sp.pos += speed * dt;
                const int frame = sp.frames[size_t(int(sp.pos)) % sp.frames.size()];
                Frame(cell + "skill_icon_core1", frame - 1, false);
                Frame(cell + "skill_icon_core2", frame - 1, false);
                if (sp.t >= sp.total) {
                    sp.active = false, sp.flashing = true, sp.flashT = 14 / 60.0f;
                    Frame(cell.substr(0, cell.size() - 1), 1, true);  // post-learning flash: frames 2-15
                } else {
                    continue;
                }
            }
            if (sp.flashing) {
                sp.flashT -= dt;
                if (sp.flashT <= 0) sp.flashing = false;
            } else {
                Frame(cell.substr(0, cell.size() - 1), 0, false);  // the cell's steady frame (2-15 play skill_flash)
            }
            {
                const int frame = v.skill[c][i].empty() ? 1 : IconFrame(v.skill[c][i]);
                Frame(cell + "skill_icon_core1", frame - 1, false);
                Frame(cell + "skill_icon_core2", frame - 1, false);
                lastSkill_[c][i] = v.skill[c][i];
            }
            const float r = v.skill[c][i].empty() ? 1 : v.ready[c][i];
            {
                const float y = (r <= 0 || r >= 1) ? 100 : 100 * r;
                for (const char* m : {"skill_icon_mask", "skill_icon_mask2"}) {
                    SetNum(cell + m, "_xscale", 100);
                    SetNum(cell + m, "_yscale", y);
                }
                lastReady_[c][i] = r;
            }
        }
}

// The minimap inside the HUD movie, as the native attaches it (map_map / me are empty placeholders at the ring
// centre; the icon art is the movie's exported mapI_* symbols). The image: map_map.mapRot (rotation + scale) holding
// mapRot.mapImg (offset so the centre uv sits at the origin) with the stage minimap as loaded content, clipped to the
// ring. Icons: map_map.icon<i> attached from their symbols, upright, at the rotated positions; out-of-view icons
// are hidden, castles clamped to the ring edge. Zoom / rotation: see main.cpp (fitted to the clone, INFERRED).
void OriginalHud::Map(const HudValues& v) {
    const As2Value map = Clip("HUD.MapSet.map_map");
    if (!map.IsObject() || v.mapImage.empty()) return;
    As2Value rot = vm_.Get(map, "mapRot");
    if (!rot.IsObject()) {
        rot = vm_.CallMethod(map, "createEmptyMovieClip", {As2Value::Str("mapRot"), As2Value::Num(1)});
        if (rot.IsObject()) vm_.CallMethod(rot, "createEmptyMovieClip", {As2Value::Str("mapImg"), As2Value::Num(1)});
    }
    const As2Value img = rot.IsObject() ? vm_.Get(rot, "mapImg") : As2Value{};
    if (!img.IsObject() || !img.o->clip) return;
    const float diameter = 2 * ringR;  // stage pixels across the ring
    const float scale = diameter / (v.mapSpan * v.mapW);
    vm_.Set(rot, "_rotation", As2Value::Num(v.mapAngle * 57.29578));
    vm_.Set(rot, "_xscale", As2Value::Num(scale * 100));
    vm_.Set(rot, "_yscale", As2Value::Num(scale * 100 * v.mapW / v.mapH));
    vm_.Set(img, "_x", As2Value::Num(-v.mapU * v.mapW));
    vm_.Set(img, "_y", As2Value::Num(-v.mapV * v.mapH));
    SgfxInstance& inst = *img.o->clip;
    inst.loadedImage = v.mapImage, inst.loadedW = v.mapW * 20, inst.loadedH = v.mapH * 20;
    inst.loadedClip[0] = ringX * 20, inst.loadedClip[1] = ringY * 20, inst.loadedClip[2] = ringR * 20;
    // Icons above the image.
    const float c = std::cos(v.mapAngle), sn = std::sin(v.mapAngle);
    for (size_t i = 0; i < v.icons.size(); ++i) {
        const auto& ic = v.icons[i];
        const std::string name = "icon" + std::to_string(i);
        As2Value clip = vm_.Get(map, name);
        if (i >= iconSymbols_.size() || iconSymbols_[i] != ic.symbol || !clip.IsObject()) {
            if (clip.IsObject()) vm_.CallMethod(clip, "removeMovieClip", {});
            clip = vm_.CallMethod(map, "attachMovie", {As2Value::Str(ic.symbol), As2Value::Str(name), As2Value::Num(10 + double(i))});
            if (iconSymbols_.size() <= i) iconSymbols_.resize(i + 1);
            iconSymbols_[i] = ic.symbol;
        }
        if (!clip.IsObject()) continue;
        const float dx = (ic.u - v.mapU) / v.mapSpan * diameter, dy = (ic.v - v.mapV) / v.mapSpan * diameter * v.mapW / v.mapH;
        float x = dx * c - dy * sn, y = dx * sn + dy * c;
        const float d = std::hypot(x, y);
        bool show = d <= ringR;
        if (!show && ic.clampToRing) x *= ringR / d, y *= ringR / d, show = true;
        vm_.Set(clip, "_x", As2Value::Num(x));
        vm_.Set(clip, "_y", As2Value::Num(y));
        vm_.Set(clip, "_visible", As2Value::Bool(show));
        if (ic.symbol == "mapI_me") vm_.Set(clip, "_rotation", As2Value::Num(v.arrowAngle));
        vm_.CallMethod(clip, "gotoAndStop", {As2Value::Num(1)});  // steady state (frames 2.. are pulse / alert animations)
    }
    for (size_t i = v.icons.size(); i < iconSymbols_.size(); ++i)  // fewer icons than last frame
        if (const As2Value clip = vm_.Get(map, "icon" + std::to_string(i)); clip.IsObject())
            vm_.Set(clip, "_visible", As2Value::Bool(false));
}

// Timer (C08A00): <0 infinite (mugen); 0 or >= 60 normal digits; 10..59 red digits; 1..9 the flash digits and a
// repeating frame 1-10 animation on the timer root. Digits: minutes left (unpadded), the authored ":" centre, two-digit
// seconds right, as the clone shows ("14:24", "1:07", "0 07").
void OriginalHud::Timer(int seconds, float dt) {
    const std::string t = "HUD.MapSet.map_TimeSet.";
    const int state = seconds < 0 ? 4 : (seconds == 0 || seconds >= 60) ? 1 : seconds >= 10 ? 2 : 3;
    if (state != lastTimerState_) {
        Show(t + "mugen", state == 4);
        for (const char* n : {"time_left", "time_center", "time_right"}) Show(t + n, state == 1);
        for (const char* n : {"time_red_left", "time_red_center", "time_red_right"}) Show(t + n, state == 2 || state == 3);
        for (const char* n : {"time_flash_left", "time_flash_right"}) Show(t + n, state == 3);
        if (state == 3) {
            timerAnim_ = 0;
            Frame("HUD.MapSet.map_TimeSet", 0, true);
        } else {
            Frame("HUD.MapSet.map_TimeSet", 0, false);
        }
        lastTimerState_ = state;
    }
    if (state == 3) {  // repeating 1-10 at 60 fps
        timerAnim_ += dt * 60;
        if (timerAnim_ >= 10) timerAnim_ = std::fmod(timerAnim_, 10.0f);
        Frame("HUD.MapSet.map_TimeSet", int(timerAnim_), false);
    }
    if (seconds == lastSeconds_ || state == 4) return;
    lastSeconds_ = seconds;
    const int minutes = std::min(99, seconds / 60), secs = seconds % 60;
    char m[8], s[8];
    std::snprintf(m, sizeof(m), "%d", minutes);
    std::snprintf(s, sizeof(s), "%02d", secs);
    const bool red = state == 2 || state == 3;
    SetText(t + (red ? "time_red_left" : "time_left"), m);
    SetText(t + (red ? "time_red_right" : "time_right"), s);
    if (state == 3) {
        SetText(t + "time_flash_left.Text", m);
        SetText(t + "time_flash_right.Text", s);
    }
}

}  // namespace hw
