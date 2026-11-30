// Mission-script natives for the tutorial / campaign scripts (MissionScript::Host::Call -> Game::MissionNative).
// Each native's effect is what its name and the scripts' use establish; the native bodies are not recovered unless
// noted. Presentation (dialogs, banner text, fades) is state the app shows (main.cpp).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "game.h"
#include "json.h"
#include "script.h"

using namespace DirectX;

namespace hw {

namespace {
constexpr float kDegM = 3.14159265f / 180.0f;
// Native skill kind enum (Codex native_gap_recovery_20261108/output/skill_icons.json "enums"): the scripts' SCR_* skill
// constants carry these values (script_consts.inc: SCR_SMASH 1, SCR_CHARGE 11 ...).
const std::pair<int, const char*> kSkillEnum[] = {
    {0, "SKILL_KIND_UNKNOWN"},
    {1, "SKILL_W_SMASH"},
    {2, "SKILL_W_RUSH"},
    {3, "SKILL_W_SPINNING_BLADE"},
    {4, "SKILL_W_CHARGE_ATTACK"},
    {5, "SKILL_W_ROCKETMAN"},
    {6, "SKILL_W_STONE"},
    {7, "SKILL_W_ROAR"},
    {8, "SKILL_W_SUPER_GUARD"},
    {9, "SKILL_TEAM_W_CHEER"},
    {10, "SKILL_TEAM_W_PHALANX"},
    {11, "SKILL_TEAM_W_CHARGE"},
    {12, "SKILL_M_FIRE_BALL"},
    {13, "SKILL_M_LIGHTNING_BOLT"},
    {14, "SKILL_M_WIND_BLAST"},
    {15, "SKILL_M_FROST_SHOT"},
    {16, "SKILL_M_FIRE_BALL_S"},
    {17, "SKILL_M_LIGHTNING_BOLT_S"},
    {18, "SKILL_M_WIND_BLAST_S"},
    {19, "SKILL_M_FROST_SHOT_S"},
    {20, "SKILL_M_ENCHANT_FIRE"},
    {21, "SKILL_M_ENCHANT_LIGHTNING"},
    {22, "SKILL_M_ENCHANT_WIND"},
    {23, "SKILL_M_ENCHANT_ICE"},
    {24, "SKILL_M_LIGHTNING_STRIKE"},
    {25, "SKILL_M_PILLAR_BOMB"},
    {26, "SKILL_M_WIND_TRAP"},
    {27, "SKILL_M_BLIZZARD"},
    {28, "SKILL_TEAM_M_METEOR_STORM"},
    {29, "SKILL_TEAM_M_LIGHTNING_ARROWS"},
    {30, "SKILL_TEAM_M_TORNADO"},
    {31, "SKILL_C_HEALING"},
    {32, "SKILL_C_DISPEL"},
    {33, "SKILL_C_REINCARNATION"},
    {34, "SKILL_C_SANCTUARY"},
    {35, "SKILL_C_CONSTRUCT"},
    {36, "SKILL_C_RUN_THROUGH"},
    {37, "SKILL_C_ARMOR_PLATE"},
    {38, "SKILL_C_WALL"},
    {39, "SKILL_TEAM_C_SACRED_SONG"},
    {40, "SKILL_TEAM_C_TRANSPORT"},
    {41, "SKILL_TEAM_C_HAPPY_MIRACLE"},
    {42, "SKILL_B_DOUBLE_SPINNING"},
    {43, "SKILL_B_WEAPON_THROW"},
    {44, "SKILL_B_FURY"},
    {45, "SKILL_TEAM_B_ROCKETARMY"},
    {46, "SKILL_S_WIND_WARP"},
    {47, "SKILL_S_WIND_WARP_EXEC"},
    {48, "SKILL_S_CAPTURE"},
    {49, "SKILL_S_CYCLONE"},
    {50, "SKILL_TEAM_S_CYCLONE_SHIELD"},
    {51, "SKILL_E_REPAIR"},
    {52, "SKILL_E_REMOTE_BOMB"},
    {53, "SKILL_E_CRASH_WORK"},
    {54, "SKILL_E_UPDATE"},
    {55, "SKILL_TEAM_E_ULTIMATE_WEAPON"},
    {56, "SKILL_TEAM_E_ULTIMATE_ROBOT"},
    {57, "SKILL_TEAM_E_ULTIMATE_ROBOT_END"},
    {58, "SKILL_ROBOT_ACTION_A"},
    {59, "SKILL_ROBOT_ACTION_B"},
    {60, "SKILL_ROBOT_ACTION_Y"},
    {61, "SKILL_RESET_ENCHANT"},
    {62, "SKILL_EFFECT_SMOKE"},
    {63, "SKILL_CRUCIFIX_ROCKET"}
};
}  // namespace

std::string Game::SkillKindById(int id) {
    for (const auto& [v, k] : kSkillEnum)
        if (v == id) return k;
    return {};
}

int Game::SkillIdByKind(const std::string& kind) {
    for (const auto& [v, k] : kSkillEnum)
        if (kind == k) return v;
    return 0;
}

bool Game::NearestUnbuiltTower(XMFLOAT3& pos) const {
    const Fighter& p = player();
    float best = 1e30f;
    for (const auto& m : monuments_) {
        if (m.castle || m.owner != Team::None) continue;
        const float d = std::hypot(m.pos.x - p.pos.x, m.pos.z - p.pos.z);
        if (d < best) best = d, pos = m.pos;
    }
    return best < 1e30f;
}

bool Game::NearestEnemySiege(XMFLOAT3& pos) const {
    const Fighter& p = player();
    float best = 1e30f;
    for (const auto& sg : siege_) {
        if (!sg.built || sg.type == "Ladder" || sg.team == p.team || sg.team == Team::None) continue;
        const float d = std::hypot(sg.pos.x - p.pos.x, sg.pos.z - p.pos.z);
        if (d < best) best = d, pos = sg.pos;
    }
    return best < 1e30f;
}

bool Game::NearestOwnSiege(XMFLOAT3& pos, bool& built) const {
    const Fighter& p = player();
    float best = 1e30f;
    for (const auto& sg : siege_) {
        if ((sg.type != "Ballista" && sg.type != "Cannon") || (sg.built && sg.team != p.team && sg.team != Team::None)) continue;
        const float d = std::hypot(sg.pos.x - p.pos.x, sg.pos.z - p.pos.z);
        if (d < best) best = d, pos = sg.pos, built = sg.built;
    }
    return best < 1e30f;
}

bool Game::NearestSiegeOfType(const char* type, XMFLOAT3& pos, bool& built, const std::vector<XMFLOAT3>* skip) const {
    const Fighter& p = player();
    float best = 1e30f;
    for (const auto& sg : siege_) {
        if (sg.type != type) continue;
        bool skipped = false;
        for (const auto& s : skip ? *skip : std::vector<XMFLOAT3>{}) skipped |= std::hypot(s.x - sg.pos.x, s.z - sg.pos.z) < 50;
        if (skipped) continue;
        const float d = std::hypot(sg.pos.x - p.pos.x, sg.pos.z - p.pos.z);
        if (d < best) best = d, pos = sg.pos, built = sg.built;
    }
    return best < 1e30f;
}

bool Game::EnemyGateNear(const XMFLOAT3& at, float r) const {
    for (const auto& g : gates_)
        if (g->team != player().team && !g->broken && std::hypot(g->pos.x - at.x, g->pos.z - at.z) < r) return true;
    return false;
}

bool Game::NearestEnemyGate(XMFLOAT3& pos) const {
    float best = 1e30f;
    for (const auto& g : gates_) {
        if (g->team == player().team || g->broken) continue;
        const float d = std::hypot(g->pos.x - player().pos.x, g->pos.z - player().pos.z);
        if (d < best) best = d, pos = g->pos;
    }
    return best < 1e30f;
}

bool Game::NearestEnemy(XMFLOAT3& pos) const {
    const Fighter& p = player();
    float best = 1e30f;
    for (const auto& f : fighters_) {
        // scr_BotPlayerSetMapIconVisible(false) marks a bot the script has parked out of play (mission00 doll 300)
        if (f->team == p.team || f->state != State::Alive || !f->mapIconVisible) continue;
        const float d = std::hypot(f->pos.x - p.pos.x, f->pos.z - p.pos.z);
        if (d < best) best = d, pos = f->pos;
    }
    return best < 1e30f;
}

bool Game::NearestAlly(XMFLOAT3& pos) const {
    const Fighter& p = player();
    float best = 1e30f;
    for (const auto& f : fighters_) {
        if (f.get() == &p || f->team != p.team || f->state != State::Alive) continue;
        const float d = std::hypot(f->pos.x - p.pos.x, f->pos.z - p.pos.z);
        if (d < best) best = d, pos = f->pos;
    }
    return best < 1e30f;
}

int Game::MissionConstant(const char* name) const { return mission_ ? mission_->Constant(name) : -1; }

void Game::FireMission(const std::string& kind, long long param, const std::string& tag) {
    if (mission_) mission_->Fire(kind, param, tag);
}

// Per frame (from Update, after the script ran): traps the player is in, fades, the camera-turn callback.
void Game::MissionFrame(float dt, Camera& camera) {
    const Fighter& p = player();
    for (const Trap& t : traps_) {
        bool in = false;
        if (p.state == State::Alive) {
            const float dx = p.pos.x - t.c.x, dy = p.pos.y - t.c.y, dz = p.pos.z - t.c.z;
            if (t.sphere) {
                in = dx * dx + dy * dy + dz * dz <= t.r * t.r;
            } else {  // box: centre, full sizes, rotated about Y (degrees; sign INFERRED, symmetric boxes unaffected)
                const float c = std::cos(t.rotDeg * kDegM), s = std::sin(t.rotDeg * kDegM);
                const float lx = dx * c - dz * s, lz = dx * s + dz * c;
                in = std::abs(lx) <= t.sx / 2 && std::abs(lz) <= t.sz / 2 && dy >= -t.sy / 2 && dy <= t.sy;
            }
        }
        const bool was = trapsInside_.count(t.id) != 0;
        if (in && !was) trapsInside_.insert(t.id), FireMission("trapin", t.id), std::printf("mission: trap %lld in\n", t.id);
        if (!in && was) {
            bool other = false;  // a trap id can have several shapes
            for (const Trap& u : traps_) other = other || (u.id == t.id && &u != &t && false);
            if (!other) trapsInside_.erase(t.id), FireMission("trapout", t.id), std::printf("mission: trap %lld out\n", t.id);
        }
    }
    if (fade_ != fadeTarget_) {
        fade_ = fade_ < fadeTarget_ ? std::min(fadeTarget_, fade_ + fadeSpeed_ * dt) : std::max(fadeTarget_, fade_ - fadeSpeed_ * dt);
    }
    if (camRotActive_) {
        float d = camera.yaw - camRotFrom_;
        while (d > 3.14159265f) d -= 6.2831853f;
        while (d < -3.14159265f) d += 6.2831853f;
        camRotTurned_ += std::abs(d);
        camRotFrom_ = camera.yaw;
        if (mission_ && mission_->HasCallback("camrot", 0) == false) {
            // the callback's param is degrees x 1000: fire every registered threshold reached
        }
        for (long long thr = 1000; thr <= 360000; thr += 1000)
            if (camRotTurned_ / kDegM * 1000 >= double(thr) && mission_ && mission_->HasCallback("camrot", thr)) {
                FireMission("camrot", thr);
                camRotActive_ = false;
            }
    }
    // ANGLE_ZOOM_* set by the script (scr_SetGameCameraAngleType) or the zoom key -> PlayerCamera.json mode (game.h
    // cameraModes_; the mode -> record mapping is INFERRED).
    if (cameraAngle_ != appliedCameraAngle_ && cameraAngle_ >= 0) {  // data zoom mode (Game::cameraModes_)
        appliedCameraAngle_ = cameraAngle_;
        ApplyCameraMode(camera, cameraAngle_);
    }
}

bool Game::MissionNative(const std::string& n, const std::vector<ScriptValue>& a, ScriptValue& ret, std::string& error) {
    auto C = [&](const char* name) { return mission_ ? mission_->Constant(name) : -1; };
    auto num = [&](size_t i) { return i < a.size() ? float(a[i].Number()) : 0.0f; };
    auto integer = [&](size_t i) { return i < a.size() ? (long long)(a[i].type == ScriptValue::Type::Float ? a[i].Number() : a[i].i) : 0LL; };
    auto str = [&](size_t i) { return i < a.size() ? a[i].s : std::string(); };
    auto boolean = [&](size_t i) { return i < a.size() && a[i].i != 0; };
    auto bot = [&](long long id) -> Fighter* {
        auto it = botIds_.find(id);
        return it != botIds_.end() && it->second < fighters_.size() ? fighters_[it->second].get() : nullptr;
    };
    auto monument = [&](const std::string& tag) -> Monument* {
        for (auto& m : monuments_)
            if (m.tag == tag) return &m;
        return nullptr;
    };
    auto teamOf = [&](long long color) { return color == 1 ? Team::White : color == 0 ? Team::Black : Team::None; };
    auto colorOf = [&](Team t) { return t == Team::White ? 1 : t == Team::Black ? 0 : 2; };
    static Fighter noPlayer;  // loadMission() runs before the fighters exist: player natives then act on a stand-in
    Fighter& p = fighters_.empty() ? noPlayer : player();
    (void)error;

    // ---- presentation: dialogs, banner text, key help, fades, pause, input, camera
    if (n == "scr_OpenDialog") return dialogDoc_ = str(1), std::printf("mission: dialog %s\n", dialogDoc_.c_str()), true;
    if (n == "scr_IsOpenDialog") return ret = ScriptValue::Bool(!dialogDoc_.empty()), true;
    if (n == "scr_OpenMissionExpainText") return explainText_ = str(1), std::printf("mission: explain %s\n", explainText_.c_str()), true;
    if (n == "scr_CloseMissionExpainText") return explainText_.clear(), true;
    if (n == "scr_OpenKeyHelp") return keyHelp_ = int(integer(0)), std::printf("mission: key help %d\n", keyHelp_), true;
    if (n == "scr_CloseKeyHelp") return keyHelp_ = -1, true;
    if (n == "scr_FadeOutBlack" || n == "scr_FadeIn") {
        fadeTarget_ = n == "scr_FadeIn" ? 0.0f : 1.0f;
        fadeSpeed_ = 1.0f / std::max(0.01f, num(0));
        return true;
    }
    if (n == "scr_IsFadeFinish") return ret = ScriptValue::Bool(fade_ == fadeTarget_), true;
    if (n == "scr_PauseOn") return paused_ = true, true;
    if (n == "scr_PauseOff") return paused_ = false, true;
    if (n == "scr_SetInputDisable") return inputDisabled_ |= 1 << int(integer(0)), true;
    if (n == "scr_SetInputEnable") return inputDisabled_ &= ~(1 << int(integer(0))), true;
    if (n == "scr_SetGameCameraAngleType") {  // 4F5770: stores any mode (zero included), rebuilds, notifies
        cameraAngle_ = int(integer(0));
        PostMission("MESSAGE_CAMERA_CHANGE_ANGLE_TYPE");
        return true;
    }
    // Unset: MIDDLE assumed as the starting mode (INFERRED; the native returns its view's stored mode).
    if (n == "scr_GetGameCameraAngleType") return ret = ScriptValue::Int(cameraAngle_ >= 0 ? cameraAngle_ : C("ANGLE_ZOOM_MIDDLE")), true;
    if (n == "scr_ResetGameCameraBehind") return cameraBehindPending_ = true, true;
    if (n == "scr_ResetGameCameraDirection") {  // look from the player towards (x, z)
        const float dx = num(0) - p.pos.x, dz = num(1) - p.pos.z;
        p.heading = std::atan2(dx, dz);
        cameraBehindPending_ = true;
        return true;
    }
    if (n == "camrot.register") return camRotActive_ = true, camRotTurned_ = 0, true;

    // ---- match flow
    if (n == "scr_ForceStopGameCountDownTimer") return countdownStopped_ = true, true;
    if (n == "scr_ForceReleaseGameCountDownTimer") return countdownStopped_ = false, true;
    // Codex 4EE2F0 -> 6E77D0: a HUD display request (code 4, view 0), not a countdown control.
    if (n == "scr_HUDOpenGameBattleStart") return hudEvents_.push_back(4), true;
    for (const char* flag : {"scr_SetDisableGameBattleStart", "scr_DisableGameReward", "scr_SetDisableTacticalInfomation",
                             "scr_SetEnableGameWinDemo", "scr_SetEnablePlayerHeroPopup", "scr_SetEnableInputPlayerVoiceReaction",
                             "scr_SetEnableSkillPanelAnimation", "scr_SetEnableVoiceMacroWindowOpenWaitMode",
                             "scr_SetInterruptStageBgm", "scr_PlayStageBgm", "scr_SetDisableGimmickType", "scr_SetSleepGimmickType",
                             "scr_GimmickWakeUpEnable", "scr_CreateSceneSound"})
        if (n == flag) return true;  // recorded only (presentation / gimmick switches without a runtime counterpart yet)
    if (n == "scr_CreateSceneEffect") {
        if (str(1).rfind("Ccam02", 0) == 0) beaconId_ = integer(0), beaconPos_ = {num(2), num(3), num(4)};  // objective beacon
        SpawnEffect(str(1), {num(2), num(3), num(4)}, num(5) * kDegM);
        return true;
    }
    if (n == "scr_RemoveScene") {
        if (integer(0) == beaconId_) beaconId_ = -1;
        return true;
    }
    if (n == "scr_SetEnableTacticalBannerText") {
        if (boolean(1)) disabledBanners_.erase(int(integer(0)));
        else disabledBanners_.insert(int(integer(0)));
        return true;
    }
    if (n == "scr_SetEnableTacticalMessageLog") {
        if (boolean(1)) disabledLogs_.erase(int(integer(0)));
        else disabledLogs_.insert(int(integer(0)));
        return true;
    }
    if (n == "scr_IsConnectingGamePad") return ret = ScriptValue::Bool(false), true;  // keyboard-first version
    if (n == "scr_IsControlModeBeginner") return ret = ScriptValue::Bool(true), true;   // KeyboardCustomize control_mode 1
    if (n == "scr_GetOpenVoiceMacroWindowType") return ret = ScriptValue::Int(voiceWindow_ ? C("SCR_VOICE_MACRO_WINDOW_TYPE_TALK") : -1), true;
    if (n == "scr_PlayerGetLastVoiceMacroId") return ret = ScriptValue::Int(lastVoice_), true;
    // INFERRED: the match record counts heals given to others (the tutorial asks for two, on two allies).
    if (n == "scr_GetRecordTotalHealCount") return ret = ScriptValue::Int(playerHeals_), true;

    // ---- traps
    if (n == "scr_RegistTrapBox") {
        traps_.push_back({integer(0), false, {num(1), num(2), num(3)}, num(4), num(5), num(6), num(7), 0});
        return true;
    }
    if (n == "scr_RegistTrapSphere") return traps_.push_back({integer(0), true, {num(1), num(2), num(3)}, 0, 0, 0, 0, num(4)}), true;
    if (n == "scr_RemoveTrap") {
        std::erase_if(traps_, [&](const Trap& t) { return t.id == integer(0); });
        trapsInside_.erase(integer(0));
        return true;
    }

    // ---- monuments / gimmicks
    if (n == "scr_CompleteMonumentBuild") {
        if (Monument* m = monument(str(0))) {
            m->owner = teamOf(integer(1)), m->hp = m->buildPoint, m->progress = 0;
            FireMission("buildmonu", 0, m->tag);
        }
        return true;
    }
    if (n == "scr_GetMonumentPowerColor") return ret = ScriptValue::Int(monument(str(0)) ? colorOf(monument(str(0))->owner) : 2), true;
    // GIMMICK_BUILD_* (BREAK 0, NAUGHT 1, FREE 2, COMPLETE 3, UNKNOWN 4). INFERRED mapping from our siege state:
    // built and unmounted FREE, built and mounted COMPLETE, materials only NAUGHT, unknown tag UNKNOWN.
    if (n == "scr_GetGimmickBuildState") {
        for (const auto& sg : siege_)
            if (sg.tag == str(0))
                return ret = ScriptValue::Int(!sg.built ? C("GIMMICK_BUILD_NAUGHT") : sg.rider >= 0 ? C("GIMMICK_BUILD_COMPLETE") : C("GIMMICK_BUILD_FREE")), true;
        return ret = ScriptValue::Int(C("GIMMICK_BUILD_UNKNOWN")), true;
    }

    // ---- player
    if (n == "scr_PlayerIsCreateBody") return ret = ScriptValue::Bool(p.state == State::Alive), true;
    if (n == "scr_PlayerSetForceRespawnPosition") {
        std::printf("mission: force respawn position (%.0f, %.0f, %.0f) yaw %.0f\n", num(0), num(1), num(2), num(3));
        forceRespawn_ = true, forceRespawnPos_ = {num(0), num(1), num(2)}, forceRespawnYaw_ = num(3);
        // Called while the player is still making its match-start appearance (the scripts call it right after
        // mis_WaitPlayerCreate and name it the player's appearance point): that appearance uses it. INFERRED from the
        // script comments and the native one-shot use (631C50); the rebuild spawns before the script reaches it.
        if (firstAppearance_ && p.state == State::Alive && p.appearing) {
            p.pos = forceRespawnPos_, p.heading = forceRespawnYaw_ * kDegM, p.vel = {}, p.home = p.pos;
            forceRespawn_ = false;
            std::printf("mission: player appears at the forced position\n");
        }
        return true;
    }
    if (n == "scr_PlayerWarp") {
        p.pos = {num(0), num(1), num(2)}, p.heading = num(3) * kDegM, p.vel = {};
        cameraBehindPending_ = true;
        return true;
    }
    if (n == "scr_PlayerGetLife") return ret = ScriptValue::Float(p.state == State::Alive ? p.hp : 0), true;
    if (n == "scr_PlayerGetLifeRate") return ret = ScriptValue::Float(p.stats.hpMax > 0 ? p.hp / p.stats.hpMax : 0), true;
    if (n == "scr_PlayerGetAPRate") return ret = ScriptValue::Float(p.stats.apMax > 0 ? p.ap / p.stats.apMax : 0), true;
    if (n == "scr_PlayerSetLife") {
        p.hp = num(0);
        if (p.hp <= 0 && p.state == State::Alive) Die(p);
        return true;
    }
    if (n == "scr_PlayerSetLifeRate") return p.hp = p.stats.hpMax * num(0), true;
    if (n == "scr_PlayerSetAPRate") return p.ap = p.stats.apMax * num(0), true;
    if (n == "scr_PlayerGetJobType") {
        static const std::pair<const char*, const char*> kJobs[] = {{"warrior", "SCR_JOB_WARRIOR"}, {"cleric", "SCR_JOB_CLERIC"},
            {"mage", "SCR_JOB_MAGE"}, {"berserker", "SCR_JOB_BERSERKER"}, {"sylph", "SCR_JOB_SYLPH"}, {"engineer", "SCR_JOB_ENGINEER"}};
        for (const auto& [cls, c] : kJobs)
            if (p.cls == cls) return ret = ScriptValue::Int(C(c)), true;
        return ret = ScriptValue::Int(0), true;
    }
    if (n == "scr_PlayerLearnSkill" || n == "scr_PlayerSetCurrentSkill" || n == "scr_BotPlayerLearnSkill") {
        Fighter* f = n == "scr_BotPlayerLearnSkill" ? bot(integer(0)) : &p;
        const std::string kind = SkillKindById(int(integer(n == "scr_BotPlayerLearnSkill" ? 1 : 0)));
        auto it = skills_.find(kind);
        if (!f || it == skills_.end()) return true;
        const SkillDef* s = &it->second;
        const int cat = s->button == "A" ? 0 : s->button == "B" ? 1 : 2;
        auto& list = f->learned[cat];
        auto at = std::find(list.begin(), list.end(), s);
        if (at == list.end()) {
            if (list.size() >= 3) list.pop_back();
            list.push_back(s), at = list.end() - 1;
            std::printf("skill learned: %s: %s (%s), category %c (script)\n", f->name.c_str(), s->name.c_str(), kind.c_str(), "ABT"[cat]);
        }
        // scr_PlayerLearnSkill(skill, select): INFERRED arg 1 = also make it the current skill of its button
        // (mission01 learns Enchant Wind with true, then asks for it on A; mission02 learns Construct with false).
        const bool select = n == "scr_PlayerSetCurrentSkill" || (n == "scr_PlayerLearnSkill" && a.size() > 1 && boolean(1));
        if (n != "scr_BotPlayerLearnSkill" && (select || !f->skill[cat])) SelectSkill(*f, cat, int(at - list.begin()));
        std::printf("mission: %s %s%s\n", n.c_str(), kind.c_str(), select ? " (current)" : "");
        return true;
    }
    if (n == "scr_PlayerAddExperience") {  // a fraction of the current level's span (INFERRED unit)
        if (p.level < 5) {
            const float span = levelExp_[p.level + 1] - levelExp_[p.level];
            const auto ev = expEvents_.find("KillEnemyLow");
            const bool saved = expEnabled_;
            expEnabled_ = true;
            if (ev != expEvents_.end() && ev->second.exp > 0) AddExp(p, "KillEnemyLow", span * num(0) / ev->second.exp);
            expEnabled_ = saved;
        }
        return true;
    }
    if (n == "scr_PlayerSetEnableGetExperience") return expEnabled_ = boolean(0), true;
    if (n == "scr_PlayerDisableLearningSkillByLevelUp") return playerLearnOnLevel_ = false, true;
    if (n == "scr_BotPlayerDisableLearningSkillByLevelUp") return botLearnOnLevel_ = false, true;
    // Arg 0 is the job family the profile replaces (0 warrior, 1 cleric, 2 mage; cam_TUTORIAL_01 lessons pass
    // 0/PlayerWarrior, 2/PlayerMage, 1/PlayerCleric). INFERRED: the tutorial sets one family, so the player takes it.
    if (n == "scr_PlayerSetFixedProfile") {
        if (integer(0) >= 0 && integer(0) <= 2) {
            const Json prof = missionJson_["JsonCampaignMission"]["profileDetail_"][str(1)];
            std::string job = prof["JobType"].String();
            for (auto& ch : job) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            // The profile's equipment: Equip<Slot> names -> itemDetail_ ItemID (item levels / buffs not applied yet).
            std::map<std::string, std::string> equip;
            const Json& items = missionJson_["JsonCampaignMission"]["itemDetail_"];
            for (const auto& [key, slot] : {std::pair<const char*, const char*>{"EquipWeapon", "weapon"}, {"EquipShield", "shield"},
                                            {"EquipHead", "head"}, {"EquipBody", "body"}}) {
                const std::string id = items[prof[key].String()]["ItemID"].String();
                if (!id.empty()) equip[slot] = id;
            }
            if (!fighters_.empty()) ApplyPlayerProfile(job.empty() ? p.cls : job, equip), ApplyGear(player(), ProfileGear(str(1)));
            std::printf("mission: player profile %s (%s, %zu items)\n", str(1).c_str(), job.c_str(), equip.size());
        }
        return true;
    }

    // ---- bots
    if (n == "scr_BotPlayerRegistAndCreate") {
        const Json prof = missionJson_["JsonCampaignMission"]["profileDetail_"][str(1)];
        std::string job = prof["JobType"].String();
        for (auto& ch : job) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (job.empty()) job = "warrior";
        const Team team = teamOf(integer(2));
        std::map<std::string, std::string> equip;  // the profile's gear (itemDetail_ ItemID), as for the player
        const Json& items = missionJson_["JsonCampaignMission"]["itemDetail_"];
        for (const auto& [key, slot] : {std::pair<const char*, const char*>{"EquipWeapon", "weapon"}, {"EquipShield", "shield"},
                                        {"EquipHead", "head"}, {"EquipBody", "body"}}) {
            const std::string id = items[prof[key].String()]["ItemID"].String();
            if (!id.empty()) equip[slot] = id;
        }
        auto f = BuildFighter(team, true, dataDir_, job, equip.empty() ? nullptr : &equip);
        if (!prof["Name"].String().empty()) f->name = prof["Name"].String();
        f->scriptId = integer(0);
        ApplyGear(*f, ProfileGear(str(1)));
        const std::string behaviour = missionJson_["JsonCampaignMission"]["botDetail_"]
                                          [prof["BotDetailID"].String()]["BehaviorType"].String();
        f->scriptHold = behaviour == "BEHAVIOR_STAY";
        f->defendHome = behaviour == "BEHAVIOR_DEFENSE";
        f->tracking = behaviour == "BEHAVIOR_TRACKING";
        {
            const Json& det = missionJson_["JsonCampaignMission"]["botDetail_"][prof["BotDetailID"].String()];
            if (det.IsObject()) {
                f->botAttack = det["IsAttack"].Bool(true), f->botSkill = det["IsSkillAttack"].Bool(true);
                f->botBreak = det["IsMonumentBreak"].Bool(true), f->respawnEnabled = det["IsRespawn"].Bool(true);
                if (det["BehaviorParamF"].type() == Json::Type::Number) f->defendRadius = float(det["BehaviorParamF"].Number());
            }
        }
        botIds_[integer(0)] = fighters_.size();
        fighters_.push_back(std::move(f));
        // Registration and sortie are separate commands (Codex TUTORIAL_NATIVE_FOLLOWUP): the bot exists but stays
        // out of the world until scr_BotPlayerSpawnToWorld / SpawnToMonument sends it out.
        {
            Fighter& nb = *fighters_.back();
            nb.state = State::Dead;
            nb.awaitingSortie = true;
            SetFighterVisible(nb, false);
        }
        std::printf("mission: bot %lld %s (%s, %s, %s)\n", integer(0), fighters_.back()->name.c_str(), str(1).c_str(),
                    job.c_str(), behaviour.c_str());
        return true;
    }
    if (Fighter* b = (n.rfind("scr_BotPlayer", 0) == 0 && !a.empty() && a[0].type != ScriptValue::Type::String) ? bot(integer(0)) : nullptr) {
        if (n == "scr_BotPlayerSpawnToWorld") {
            if (b->state != State::Alive) b->state = State::Alive, b->hp = b->stats.hpMax, b->stateTime = 0;
            b->awaitingSortie = false;
            b->pos = {num(1), num(2), num(3)}, b->heading = num(4) * kDegM, b->vel = {};
            b->home = b->pos;
            SetFighterVisible(*b, true);
            return true;
        }
        if (n == "scr_BotPlayerSpawnToMonument") {
            if (Monument* m = monument(str(1))) Spawn(*b, *m), b->awaitingSortie = false;
            return true;
        }
        // ActionTrigger(true) releases the bot and lets it attack (the practice dummies are IsAttack false until the
        // script triggers them, INFERRED); breaking buildings stays per IsMonumentBreak.
        if (n == "scr_BotPlayerSetActionTrigger") return b->scriptHold = !boolean(1), b->botAttack = b->botAttack || boolean(1), true;
        // (bot, mode, area, ?): SCR_ACTION_MODE_DEFENSE holds the area of mission trap `area` (the tutorial passes trap
        // ids); other modes and the fourth argument are not recovered (the bot then plays freely).
        if (n == "scr_BotPlayerEnableInterruptActionMode") {
            b->scriptHold = false;
            b->defendTrap = integer(1) == C("SCR_ACTION_MODE_DEFENSE") ? integer(2) : -1;
            return true;
        }
        if (n == "scr_BotPlayerDisableInterruptActionMode") return b->defendTrap = -1, true;
        if (n == "scr_BotPlayerGetLife") return ret = ScriptValue::Float(b->state == State::Alive ? b->hp : 0), true;
        if (n == "scr_BotPlayerGetLifeRate") return ret = ScriptValue::Float(b->state == State::Alive && b->stats.hpMax > 0 ? b->hp / b->stats.hpMax : 0), true;
        if (n == "scr_BotPlayerSetLifeRate") return b->hp = b->stats.hpMax * num(1), true;
        if (n == "scr_BotPlayerSetLifeRecover") return b->lifeRecover = boolean(1), true;
        if (n == "scr_BotPlayerSetRespawnEnable") return b->respawnEnabled = boolean(1), true;
        if (n == "scr_BotPlayerSetMapIconVisible") return b->mapIconVisible = boolean(1), true;
        // Codex (native 4F3230 / 3FBB10): 1 no active element, 2 Fire, 3 Lightning, 4 Wind, 5 Ice.
        if (n == "scr_BotPlayerGetEnchant") return ret = ScriptValue::Int(EnchantType(*b)), true;
        if (n == "scr_BotPlayerSetVoiceReactionNextHeal") return true;
    }
    if (n.rfind("scr_BotPlayer", 0) == 0 && !a.empty() && a[0].type != ScriptValue::Type::String && !bot(integer(0))) {
        if (n == "scr_BotPlayerGetLife" || n == "scr_BotPlayerGetLifeRate") return ret = ScriptValue::Float(0), true;
        if (n == "scr_BotPlayerGetEnchant") return ret = ScriptValue::Int(0), true;  // missing bot (Codex: 0)
        return true;  // an unregistered bot id: nothing to do
    }
    if (n == "scr_BotPlayerSetSyncBreakCastleMonumentWithPlayer") return true;
    return false;
}

}  // namespace hw
