#include "game.h"
#include <cstring>
#include "bfbr.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

#include "dds.h"
#include "json.h"
#include "rrm.h"
#include "script.h"
#include "ui.h"

using namespace DirectX;

namespace hw {
namespace {

constexpr float kDeg = 3.14159265f / 180.0f;

// Values not present in the data are marked; see docs/GAMEPLAY_RESEARCH.md.
constexpr float kRebirthTime = 8;              // sq_test_game_config.nut "RebirthTimer" (debug fallback only)
constexpr float kCastleSpawnDistance = 1215;   // tutorial force-respawn point vs White castle monument (sligB)
constexpr float kTowerSpawnDistance = 400;     // ESTIMATE: tower model radius ~300 + margin
constexpr float kTowerInteractRadius = 450;    // ESTIMATE
constexpr const char* kBuildHammerModels[] = {"cwea610", "cwea600"};  // shipped wooden mallet and gold 24K hammer
// Tower build/destroy amount: GimmickModelParam prototypes_ FieldMonument buildPoint_ (1000), see Monument::buildPoint.
// INFERRED x100 (docs/NATIVE_TRACES.md): the only native constant scaling of MoveSpeed (+0x84) is x100.0 (RVA
// 0x6961FB), and PlayerBasicParam's absolute speeds (runThroughSpeed_ 1120, chargeSpeed_ 1400, rushSpeed_ 1600)
// fit a base run of ~850/s, not the earlier 420 placeholder. The locomotion integrator itself is not traced yet.
constexpr float kMoveSpeedToWorld = 100.0f;
// Native gravity step 0x699040: per-frame drop += 1.4 x 10000 x dt^2 (g = 14000 units/s^2), clamped at
// 6000 x dt (terminal fall speed 6000 units/s). LITERAL constants.
constexpr float kGravity = 14000, kTerminalFall = 6000;
constexpr float kAppearDelay = 4, kAppearFrames = 15;  // appear_respawn: scale (0,1.25,0) -> 1 after frame 4
constexpr float kRadius = 22, kStepHeight = 28, kHeight = 110;  // ESTIMATE: capsule

using TextureLookup = std::function<const BresEntry*(const std::string& ddsName)>;

// Material textures from the model's own container, then the optional shared lookup (e.g. gall01.bres).
std::vector<const DdsImage*> TexturesFor(const Model& m, const Bres& bres, std::vector<std::unique_ptr<DdsImage>>& keep,
                                         const TextureLookup& shared = {}) {
    std::vector<const DdsImage*> out;
    for (const auto& mat : m.materials) {
        std::string stem = mat.texture.substr(0, mat.texture.find_last_of('.'));
        const BresEntry* e = stem.empty() ? nullptr : bres.Find(stem + ".dds");
        if (!e && !stem.empty() && shared) e = shared(stem + ".dds");
        if (!e) {
            out.push_back(nullptr);
            continue;
        }
        keep.push_back(std::make_unique<DdsImage>(ParseDds(e->data)));
        out.push_back(keep.back().get());
    }
    return out;
}

const Clip* FindClip(const std::vector<Clip>& clips, const std::string& name) {
    for (const auto& c : clips)
        if (c.name == name) return &c;
    return nullptr;
}

const char* TeamName(Team t) { return t == Team::White ? "White" : t == Team::Black ? "Black" : "neutral"; }

// Head texture (greyscale) x skin colour, then eye and mouth decals over it (all premultiplied BGRA).
// ESTIMATE: SKIN_COLOR_00's value is not in the data (likely in the exe); a light skin tone is used.
DdsImage ComposeFace(const DdsImage& head, const DdsImage& eye, const DdsImage& mouth) {
    const float skin[3] = {1.0f, 0.86f, 0.74f};  // R, G, B
    const uint32_t w = std::max({head.width, eye.width, mouth.width}), h = std::max({head.height, eye.height, mouth.height});
    DdsImage out;
    out.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    out.width = w;
    out.height = h;
    out.mips.push_back({w, h, w * 4, 0});
    out.pixels.assign(size_t{w} * h * 4, 0);
    auto sample = [](const DdsImage& img, uint32_t x, uint32_t y, uint32_t w, uint32_t h) -> const uint8_t* {
        if (img.pixels.empty()) return nullptr;
        uint32_t sx = x * img.width / w, sy = y * img.height / h;
        return &img.pixels[(size_t{sy} * img.width + sx) * 4];
    };
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t* d = &out.pixels[(size_t{y} * w + x) * 4];
            if (const uint8_t* s = sample(head, x, y, w, h)) {
                for (int c = 0; c < 3; ++c) d[c] = uint8_t(std::min(255.0f, s[c] * skin[2 - c]));  // BGR order
                d[3] = s[3];
            }
            for (const DdsImage* decal : {&eye, &mouth})
                if (const uint8_t* s = sample(*decal, x, y, w, h)) {
                    const float inv = 1.0f - s[3] / 255.0f;  // premultiplied "over"
                    for (int c = 0; c < 4; ++c) d[c] = uint8_t(std::min(255.0f, s[c] + d[c] * inv));
                }
        }
    return out;
}

float WrapAngle(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

}  // namespace

// The campaign mission script's view of the match (MissionScript::Host, script.h).
struct Game::MissionHost : MissionScript::Host {
    Game& g;
    explicit MissionHost(Game& game) : g(game) {}
    int Const(const char* name) const { return g.mission_ ? g.mission_->Constant(name) : -1; }
    int GameState() override {
        if (!g.matchStarted_) return Const("GAME_STATE_START_COUNT_DOWN");
        if (g.MatchOver()) return Const("GAME_STATE_SET");
        return Const("GAME_STATE_PLAYING");
    }
    void SetRebirthTime(int target, int type, float seconds) override {
        if (target < 0 || target >= 3 || type < 0 || type >= 4) return;
        if (!(seconds >= -2147483648.0f && seconds < 2147483648.0f)) return;
        g.rebirth_.overrides[target][type] = int(seconds);
        std::printf("mission: rebirth time target %d type %d = %d s\n", target, type, int(seconds));
    }
    void MissionResult(const std::string& r) override {
        g.missionResult_ = r;
        std::printf("mission: result %s\n", r.c_str());
    }
    void CloseMissionConditionText(int index) override { std::printf("mission: close condition text %d\n", index); }
    bool Call(const std::string& name, const std::vector<ScriptValue>& args, ScriptValue& ret, std::string& error) override {
        return g.MissionNative(name, args, ret, error);
    }
    bool PlayerPowerColor(int& c) override {
        c = g.team_ == Team::White ? 1 : 0;  // POWER_COLOR_WHITE 1 / BLACK 0 (sq_startup.nut)
        return true;
    }
    bool TeamTotalKillCount(int color, int& kills) override {
        kills = g.kills_[color == 1 ? int(Team::White) : int(Team::Black)];
        return true;
    }
    bool BotSetMarchCastleMonument(int team, bool on) override {
        if (team < 0 || team > 1) return false;
        g.botMarchCastle_[team] = on;
        return true;
    }
    bool BotSetEnableDamageCastleMonument(int team, bool on) override {
        if (team < 0 || team > 1) return false;
        g.botDamageCastle_[team] = on;
        return true;
    }
};

Game::Game() = default;
Game::~Game() = default;

void Game::PostMission(const char* message) {
    if (!mission_) return;
    const int m = mission_->Constant(message);
    if (m >= 0) mission_->Post(m);
}

int Game::RebirthTime(const Fighter& f) const { return RebirthTimeFor(f.team, f.bot); }

int Game::RebirthTimeFor(Team team, bool bot) const {
    // The offline match currently requests SPECIAL with a normal fallback. Mapping all native death
    // records, penalty conditions and duration modifiers to match events is still open (6F19B0).
    const int target = bot ? (team == Team::White ? 1 : 2) : 0;
    return rebirth_.Duration(target, RebirthKind::Special, false);
}

std::string Game::MissionInfo() const {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "mission running=%d result=%s kills W%d B%d rebirth W%d B%d",
                  mission_ && mission_->Running() ? 1 : 0, missionResult_.empty() ? "-" : missionResult_.c_str(),
                  kills_[int(Team::White)], kills_[int(Team::Black)],
                  RebirthTimeFor(Team::White, true), RebirthTimeFor(Team::Black, true));
    return buf;
}

void Game::Init(Renderer& renderer, const Bres& stage, const std::string& stageName,
                const std::filesystem::path& dataDir, const PlayOptions& options) {
    renderer_ = &renderer;
    team_ = options.team;
    {   // match id for the once-only reward claim: wall-clock time + 32 random bits (not game state; no gameplay effect)
        std::random_device rd;
        char id[48];
        std::snprintf(id, sizeof id, "%s-%lld-%08x", stageName.c_str(),
                      static_cast<long long>(std::time(nullptr)), rd());
        matchId_ = id;
    }
    passiveBots_ = options.passiveOpponents;
    playerLevel_ = options.level;
    skillPattern_ = options.skillPattern;
    {
        const Json table = LoadJson(dataDir / "json" / "stage" / "gemini_stage_table.json");
        const Json& st = table["JsonStageInfomationTable"]["stage_"][stageName];
        matchTime_ = float(st["PlayTime"].Number(matchTime_));
        bgmId_ = int(st["BgmId"].Number(0));
    }
    {
        // GameEnvironment modeSetting_ <mode> GameSeedSetting -> seedSetting_ (Mode_Wars -> SinglePlay):
        // The four timer kinds share these three seed defaults.
        const Json env = LoadJson(dataDir / "json" / "game" / "GameEnvironment.json")["JsonGameEnvironment"];
        const std::string seed = env["modeSetting_"][options.mode]["GameSeedSetting"].String();
        const Json& s = env["seedSetting_"][seed];
        if (seed.empty() || !s.IsObject()) throw std::runtime_error("GameEnvironment: no seed setting for " + options.mode);
        rebirth_ = {};
        rebirth_.normal = int(s["NormalRebirthTime"].Number(kRebirthTime));
        rebirth_.penalty = int(s["PenaltyRebirthTime"].Number(rebirth_.normal));
        rebirth_.menu = int(s["MenuRespawnRebirthTime"].Number(rebirth_.normal));
        botAttackFrequency_ = float(s["BotAttackFrequency"].Number(1));
        std::printf("play: mode %s, seed %s: NormalRebirthTime %d s\n", options.mode.c_str(), seed.c_str(), rebirth_.normal);
        if (!options.difficulty.empty()) {  // which difficulty a mode uses is not in the data: explicit option only
            const Json& d = env["difficulty_"][options.difficulty];
            if (!d.IsObject()) throw std::runtime_error("GameEnvironment: no difficulty " + options.difficulty);
            for (const auto& [team, key] : {std::pair{Team::White, "White"}, std::pair{Team::Black, "Black"}}) {
                damageTaken_[int(team)] = float(d[std::string(key) + "NormalDamageRate"].Number(1));
                apUse_[int(team)] = float(d[std::string(key) + "UseAPRate"].Number(1));
            }
            std::printf("play: difficulty %s: damage taken White x%.2f Black x%.2f, AP use White x%.2f Black x%.2f\n",
                        options.difficulty.c_str(), damageTaken_[1], damageTaken_[2], apUse_[1], apUse_[2]);
        }
    }
    if (options.audio) {
        audio_ = std::make_unique<Audio>(dataDir);
        // Options volumes (save profile settings, 0..20 slider units; 10 = full gain: ASSUMED mapping, the native
        // conversion is not recovered) per sound bank.
        audio_->SetGroupGain("BGM", options.bgmGain);
        audio_->SetGroupGain("Se", options.seGain);
        audio_->SetGroupGain("Voice", options.voiceGain);
    }
    for (const auto& e : stage.entries) {
        std::string n = Lower(e.name);
        if (n.size() > 4 && n.ends_with(".ccp") && n.find("_chit") != std::string::npos) collision_.AddCcp(e.data);
        // _Dhit is the camera's collision (RECOVERED 7469C0 signature DHIT = FIL_CAMERA; work/claude/extract_20261110/
        // FINDINGS.md 1.2-1.5); characters never touch it.
        if (n.ends_with(".ccp") && n.find("_dhit") != std::string::npos) cameraCollision_.AddCcp(e.data);
        static const char* extra = std::getenv("HW_COLL_EXTRA");  // research: also the _dhit / _ehit sets
        if (extra && n.ends_with(".ccp") && n.find(extra) != std::string::npos) collision_.AddCcp(e.data);
        if (n == "navi000.spd") nav_.Load(e.data);
        if (n == "path000.spd") graph_.Load(e.data);
        if (n.ends_with(".gpt"))
            for (auto& p : ParseGpt(e.data)) stagePaths_.push_back(std::move(p));
    }
    if (!stagePaths_.empty()) std::printf("play: %zu stage paths (.gpt)\n", stagePaths_.size());
    if (!graph_.Empty())
        std::printf("play: route graph %zu nodes, %zu edges (path000.spd)\n", graph_.NodeCount(), graph_.EdgeCount());
    collision_.Build();
    cameraCollision_.Build();
    if (!collision_.TriangleCount()) throw std::runtime_error("stage has no _Chit collision");

    // Player parameters from the game's own tables.
    Json basic = LoadJson(dataDir / "json" / "player" / "PlayerBasicParam.json")["JsonPlayerParam"]["basicParam_"]["normal"];
    turnSpeed_ = float(basic["turnSpeed_"].Number(turnSpeed_));
    attackTurnSpeed_ = float(basic["attackTurnSpeed_"].Number(attackTurnSpeed_));
    fallDieY_ = float(basic["fallDieY_"].Number(fallDieY_));
    fallDistance_ = float(basic["fallDistance_"].Number(fallDistance_));
    fallDamageDistance_ = float(basic["fallDamageDistance_"].Number(fallDamageDistance_));
    fallDamageDistanceMax_ = float(basic["fallDamageDistanceMax_"].Number(fallDamageDistanceMax_));
    fallDamageHp_ = float(basic["fallDamageHp_"].Number(fallDamageHp_));
    fallDamageHpMax_ = float(basic["fallDamageHpMax_"].Number(fallDamageHpMax_));
    attackSpeedRate_ = float(basic["attackSpeedRate_"].Number(attackSpeedRate_));
    guardSpeedRate_ = float(basic["guardSpeedRate_"].Number(guardSpeedRate_));
    damageSpeedRate_ = float(basic["damageSpeedRate_"].Number(damageSpeedRate_));
    backDamageSpeedRate_ = float(basic["backDamageSpeedRate_"].Number(backDamageSpeedRate_));
    damageRotRate_ = float(basic["damageRotRate_"].Number(damageRotRate_));
    backDamageRotRate_ = float(basic["backDamageRotRate_"].Number(backDamageRotRate_));
    damageColorTime_ = float(basic["damageColorTime_"].Number(damageColorTime_));
    faintTime_ = float(basic["faintTime_"].Number(faintTime_));
    enchantDuration_ = float(basic["enchantDuration_"].Number(enchantDuration_));
    furyDuration_ = float(basic["furyDuration_"].Number(furyDuration_));
    furyDamageAttackLvl_ = float(basic["furyDamageAttackLvl_"].Number(furyDamageAttackLvl_));
    furyHpRecover_ = float(basic["furyHpRecoverSpeed_"].Number(furyHpRecover_));
    furyApRecover_ = float(basic["furyApRecoverSpeed_"].Number(furyApRecover_));
    superGuardDuration_ = float(basic["superGuardDuration_"].Number(superGuardDuration_));
    superGuardLvl_ = float(basic["superGuardLvl_"].Number(superGuardLvl_));
    rushSpeed_ = float(basic["rushSpeed_"].Number(rushSpeed_));
    rushTurnSpeed_ = float(basic["rushTurnSpeed_"].Number(rushTurnSpeed_));
    rushDuration_ = float(basic["rushDuration_"].Number(rushDuration_));
    repairSpeed_ = float(basic["repairSpeed_"].Number(repairSpeed_));
    chargeAttackSpeedRate_ = float(basic["chargeAttackSpeedRate_"].Number(chargeAttackSpeedRate_));
    captureCursorSpeed_ = float(basic["captureCursorSpeed_"].Number(captureCursorSpeed_));
    healSelectionRadius_ = float(basic["healSelectionRadius_"].Number(healSelectionRadius_));
    captureCursorDistLimit_ = float(basic["captureCursorDistLimit_"].Number(captureCursorDistLimit_));
    lightStrikeCursorSpeed_ = float(basic["lightStrikeCursorSpeed_"].Number(lightStrikeCursorSpeed_));
    lightStrikeCursorDistLimit_ = float(basic["lightStrikeCursorDistLimit_"].Number(lightStrikeCursorDistLimit_));
    rocketmanSpeed_ = float(basic["rocketmanSpeed_"].Number(rocketmanSpeed_));
    rocketmanTurnSpeed_ = float(basic["rocketmanTurnSpeed_"].Number(rocketmanTurnSpeed_));
    rocketmanTime_ = float(basic["rocketmanTime_"].Number(rocketmanTime_));
    rocketmanTakeoffSpd_ = float(basic["rocketmanTakeoffSpd_"].Number(rocketmanTakeoffSpd_));
    rocketmanHeight_ = float(basic["rocketmanHeight_"].Number(rocketmanHeight_));
    rocketmanAntigravity_ = float(basic["rocketmanAntigravityRate_"].Number(rocketmanAntigravity_));
    doubleSpinningSpeed_ = float(basic["doubleSpinningSpeed_"].Number(doubleSpinningSpeed_));
    doubleSpinningChangeTime_ = float(basic["doubleSpinningChangeTime_"].Number(doubleSpinningChangeTime_));
    enchantSelectionRadius_ = float(basic["enchantFireSelectionRadius_"].Number(enchantSelectionRadius_));
    reelSpeed_ = float(basic["reelSpeed_"].Number(reelSpeed_));
    if (basic["damageRecvColor_"].Items().size() == 3) {
        const auto& c = basic["damageRecvColor_"].Items();
        damageColor_ = {float(c[0].Number()), float(c[1].Number()), float(c[2].Number())};
    }
    strings_.Load(dataDir, "en");
    combat_.Load(dataDir);
    dataDir_ = dataDir;
    ClassActions(options.playerClass);
    LoadSkills(dataDir);
    LoadLevelUp(dataDir);
    for (const char* file : {"player.bres", "tplayer.bres"}) {
        Bres motion = LoadBres(dataDir / "motion" / file);
        for (const auto& e : motion.entries) {
            std::filesystem::path p(e.name);
            if (Lower(p.extension().string()) != ".rra") continue;
            Clip c = ParseClip(e.data);
            c.name = e.name;
            clips_.emplace(p.stem().string(), std::move(c));
        }
    }

    // Stage camera (<stage>.bres#StageCameraParam.json jsonStageCamera): fov_deg is the play camera's vertical FOV
    // (sligB / sseaB 49.97 deg; the rebuild used a fixed 45 before 2026-11-15).
    const BresEntry* cam = stage.Find(stageName + ".bres#StageCameraParam.json");
    if (!cam) cam = stage.Find("StageCameraParam.json");
    if (cam) {
        try {
            Bytes raw = cam->data;
            if (raw.size() > 4 && std::memcmp(raw.data(), "BFBR", 4) == 0) raw = DecodeBfbr(raw).data;
            const Json c = Json::Parse(std::string(raw.begin(), raw.end()))["jsonStageCamera"];
            if (c["fov_deg"].Number(0) > 1) stageFovDeg_ = float(c["fov_deg"].Number(45));
        } catch (const std::exception&) {}
    }
    std::printf("play: stage camera FOV %.2f deg\n", stageFovDeg_);
    // The stage's own stage_setting.nut, run in Squirrel 2.1.1 (script.h): initial colours, builds, file list.
    setting_ = RunStageSetting(stage, dataDir, 0);
    if (!setting_.ran || !setting_.errors.empty())
        throw std::runtime_error("stage_setting.nut failed: " + (setting_.errors.empty() ? std::string("not run") : setting_.errors.front()));
    std::printf("play: stage_setting.nut ran (Squirrel 2.1.1): %zu colours, %zu builds, %zu disabled, %zu gimmick files\n",
                setting_.colours.size(), setting_.builds.size(), setting_.disabled.size(), setting_.gimmickFiles.size());
    LoadMonuments(stageName, dataDir);
    LoadStartBarriers(stageName, dataDir);
    LoadStageGimmicks(stage, stageName, dataDir);
    if (!options.mission.empty()) {
        // The campaign mission script (cam_*.bres CM:mission00.nut) runs beside the match as in the original:
        // loadMission(), then startMission() as a coroutine resumed every frame (script.h MissionScript).
        missionHost_ = std::make_unique<MissionHost>(*this);
        mission_ = std::make_unique<MissionScript>(*missionHost_, dataDir);
        // "campaign/.../cam_X.bres" (CM:mission00.nut) or "...bres#CM:mission01.nut" (another lesson / mission).
        const size_t hash = options.mission.find('#');
        const std::string entry = hash == std::string::npos ? "CM:mission00.nut" : options.mission.substr(hash + 1);
        const auto path = dataDir / options.mission.substr(0, hash);
        try {  // the campaign's CM:mission.json: profiles / bot behaviour / skill sets the script's natives use
            const Bres cb = LoadBres(path);
            if (const BresEntry* je = cb.Find("CM:mission.json"))
                missionJson_ = Json::Parse(std::string(je->data.begin(), je->data.end()));
        } catch (const std::exception& e) {
            std::printf("play: %s CM:mission.json unreadable (%s)\n", options.mission.c_str(), e.what());
        }
        if (!mission_->Load(LoadMissionSource(path, entry), path.filename().string() + "#" + entry))
            throw std::runtime_error("mission script failed: " +
                                     (mission_->Errors().empty() ? std::string("?") : mission_->Errors().front()));
        std::printf("play: mission %s started (Squirrel 2.1.1)\n", options.mission.c_str());
    }
    countdown_ = options.startCountdown;
    if (countdown_ <= 0) StartMatch();
    for (int n : options.ownTowers)
        for (auto& m : monuments_)
            if (!m.castle && m.number == n) m.owner = team_;
    RefreshMonumentVisibility();

    fighters_.push_back(BuildFighter(team_, false, dataDir, options.playerClass, &options.playerEquip, &options.playerBuffs));
    for (const auto& name : options.playerSkills) {  // chosen skills replace the pattern's for their button
        auto it = std::find_if(skills_.begin(), skills_.end(), [&](const auto& kv) { return kv.second.name == name; });
        if (it == skills_.end()) throw std::runtime_error("unknown skill " + name);
        const std::string& b = it->second.button;
        const int slot = b == "A" ? 0 : b == "B" ? 1 : b == "T" ? 2 : -1;
        if (slot < 0) throw std::runtime_error("skill " + name + " has no button");
        // An explicit grant (tests / --skills): learned and selected first in its category, kept within the cap.
        Fighter& f = *fighters_.back();
        auto& list = f.learned[slot];
        list.erase(std::remove(list.begin(), list.end(), &it->second), list.end());
        list.insert(list.begin(), &it->second);
        if (list.size() > 3) list.pop_back();
        SelectSkill(f, slot, 0);
    }
    const Team enemy = team_ == Team::White ? Team::Black : Team::White;
    // --bot-class profiles: each bot's class is the JobType of a BotSetting botProfiles_ entry (six each of WARRIOR,
    // CLERIC, MAGE), as Revival's skirmish rosters mix sword / staff / rod bots (work/claude/goal/clone/
    // v3_match_start.png). Which profile a bot gets is not recovered: INFERRED uniform draw with the fixed-seed rng.
    {  // play camera zoom modes (Game::cameraModes_)
        const Json c = LoadJson(dataDir / "json" / "Player#PlayerCamera.json")["jsonPlayerCamera"];
        auto rec = [&](const char* n) {
            const std::string k(n);
            return CameraMode{float(c[k + "CameraDistance"].Number(0)), float(c[k + "CameraAngle"].Number(0)),
                              float(c[k + "LookAtHeightOffset"].Number(0))};
        };
        const CameraMode up = rec("ZoomUp"), in = rec("ZoomIn"), out = rec("ZoomOut"), out2 = rec("ZoomOut2");
        if (in.distance > 0 && out.distance > 0 && out2.distance > 0 && up.distance > 0) {
            cameraModes_[0] = up, cameraModes_[1] = up, cameraModes_[2] = in, cameraModes_[3] = out, cameraModes_[4] = out2;
            cameraModesLoaded_ = true;
            std::printf("camera: PlayerCamera zoom modes loaded (MIDDLE %.0f cm, %.2f deg, look-at %.0f)\n", in.distance,
                        in.pitch * 57.29578f, in.lookAt);
        }
    }
    std::vector<std::string> profileJobs;
    if (options.botClass == "profiles") {
        const Json profiles = LoadJson(dataDir / "json" / "bot" / "BotSetting.json")["JsonBotSetting"]["botProfiles_"];
        for (const auto& [name, p] : profiles.Members()) profileJobs.push_back(Lower(p["JobType"].String()));
        if (profileJobs.empty()) profileJobs.push_back("warrior");
    }
    auto botClass = [&]() {
        if (profileJobs.empty()) return options.botClass;
        return profileJobs[std::uniform_int_distribution<size_t>(0, profileJobs.size() - 1)(rng_)];
    };
    for (int i = 0; i < options.opponents; ++i) fighters_.push_back(BuildFighter(enemy, true, dataDir, botClass()));
    for (int i = 0; i < options.allies; ++i) fighters_.push_back(BuildFighter(team_, true, dataDir, botClass()));
    // startMission() once the player exists (its bots are added after it; fighters_[0] stays the player).
    if (mission_ && !mission_->Start())
        throw std::runtime_error("mission script failed: " + (mission_->Errors().empty() ? std::string("?") : mission_->Errors().front()));

    // Match start: inside the team castle (tutorial scr_PlayerSetForceRespawnPosition).
    for (auto& f : fighters_) {
        if (f->awaitingSortie) continue;  // registered mission bots wait for their scripted sortie
        auto opts = RespawnOptions(f->team);
        if (opts.empty()) throw std::runtime_error(std::string("no castle for team ") + TeamName(f->team));
        Spawn(*f, *opts.front());
    }
    const Fighter& p = player();
    std::printf("play: %zu collision triangles, %zu navmesh triangles, team %s, spawn (%.0f, %.0f, %.0f) at %s\n",
                collision_.TriangleCount(), nav_.TriangleCount(), TeamName(team_), p.pos.x, p.pos.y, p.pos.z,
                p.lastSpawnTag.c_str());
    std::printf("play: %zu actions, %zu clips, %zu opponents (runtime bot)\n", player().actions->Size(), clips_.size(),
                fighters_.size() - 1);
    if (options.opponentNear != -1 && !DebugPlaceOpponent(options.opponentNear))
        throw std::runtime_error("--opponent-near needs an opponent");
    std::printf("%s", Describe().c_str());
}

namespace {
// PlayerClassSetting styleProfile_ keys ("Enginieer" is spelled so in the data).
const char* ProfileKey(const std::string& cls) {
    return cls == "warrior" ? "Warrior" : cls == "berserker" ? "Berserker" : cls == "mage" ? "Mage" : cls == "cleric" ? "Cleric"
         : cls == "engineer" ? "Enginieer" : cls == "sylph" ? "Sylph" : nullptr;
}
}  // namespace

// Why an item cannot go into a slot for a class ("" when it can). ItemSeedParam has equip flags only for the base
// jobs (WarriorEquip / ClericEquip / MageEquip); the advanced classes use their base line's flag, as their
// styleProfile_ starting gear shows (berserker -> warrior, engineer -> cleric, sylph -> mage; INFERRED).
// Slot types: weapon WEAPON; shield SHIELD (berserker: also WEAPON, its starting set puts a second sword there);
// head HELMET / HAT / FULLFACE; body ARMOR.
std::string Game::EquipError(const Json& items, const std::string& cls, const std::string& slot, const std::string& id,
                             const std::string& dataKey) {
    const Json& it = items[id];
    if (it.type() != Json::Type::Object) return "no such item";
    const std::string base = cls == "berserker" || cls == "warrior" ? "Warrior" : cls == "engineer" || cls == "cleric"
                           ? "Cleric" : "Mage";
    if (!it[base + "Equip"].Bool()) return "not equipable by " + cls + " (" + base + "Equip)";
    const std::string type = it["ItemType"].String();
    const bool ok = slot == "weapon" ? type == "WEAPON"
                  : slot == "shield" ? type == "SHIELD" || (cls == "berserker" && type == "WEAPON")
                  : slot == "head"   ? type == "HELMET" || type == "HAT" || type == "FULLFACE"
                  : slot == "body"   ? type == "ARMOR" : false;
    if (!ok) return "item type " + type + " does not fit slot " + slot;
    if (!dataKey.empty() && it[dataKey].String().empty()) return "no model for " + dataKey;
    return "";
}

// Whether a character part id (e.g. cmet011) has its model and texture in Data/character, by the same archive rule
// BuildFighter uses. Some items name parts that 1.70 does not ship (d* ids: dmet, dful ... archives are absent).
bool Game::PartAvailable(const std::filesystem::path& dataDir, const std::string& id) {
    if (id.size() < 5) return false;
    static std::map<std::string, std::unique_ptr<Bres>> cache;  // archive name -> contents (nullptr: missing)
    const std::string pre = id.substr(0, 4);
    const std::string file = pre == "cmet" || pre == "chat" ? "cful" : pre == "ceye" || pre == "cmou" ? "cmon" : pre;
    auto it = cache.find(file);
    if (it == cache.end()) {
        const auto path = dataDir / "character" / (file + ".bres");
        it = cache.emplace(file, std::filesystem::exists(path) ? std::make_unique<Bres>(LoadBres(path)) : nullptr).first;
    }
    return it->second && it->second->Find(id.substr(0, id.size() - 1) + "0.rrm") && it->second->Find(id + ".dds");
}

// "" when every DataID_<team>_<sex> part of an item exists in Data/character.
std::string Game::ItemModelsError(const std::filesystem::path& dataDir, const Json& item) {
    for (const char* k : {"DataID_White_Man", "DataID_Black_Man", "DataID_White_Women", "DataID_Black_Women"}) {
        const std::string id = item[k].String();
        if (!id.empty() && !PartAvailable(dataDir, id)) return std::string("model ") + id + " is not in Data/character";
    }
    return "";
}

void Game::LoadSkills(const std::filesystem::path& dataDir) {
    // Non-cast skills name no action in PlayerSkillParam; the action is chosen natively. INFERRED from the
    // matching action names in player_<class>.json.
    static const std::map<std::string, std::string> kActions = {
        {"SKILL_W_SMASH", "smash"},
        {"SKILL_W_RUSH", "rush_pre"},  // player_common rush_pre -> rush; rushSpeed_/rushDuration_ (PlayerBasicParam)
        {"SKILL_W_SPINNING_BLADE", "spinning_blade_begin"},
        {"SKILL_W_CHARGE_ATTACK", "charge_attack_begin"},
        {"SKILL_W_ROCKETMAN", "rocketman_begin"},
        {"SKILL_W_ROAR", "roar"},
        {"SKILL_W_SUPER_GUARD", "super_guard_start"},
        {"SKILL_B_DOUBLE_SPINNING", "double_spinning_lv1"},
        {"SKILL_B_WEAPON_THROW", "weapon_throw"},
        {"SKILL_B_FURY", "fury"},
        {"SKILL_W_STONE", "stone"},          // player_common.json: MagicShot H_Stone01 (JsonBulletParam)
        {"SKILL_E_REPAIR", "repair_begin"},  // player_engineer.json repair_begin -> repair_loop -> repair_end
    };
    const Json all = LoadJson(dataDir / "json" / "player" / "PlayerSkillParam.json")["JsonPlayerParam"]["skillParam_"];
    for (const auto& [name, j] : all.Members()) {
        SkillDef s;
        s.name = name;
        s.kind = j["kind_"].String();
        s.button = j["button_"].String();
        s.costAP = float(j["costAP_"].Number(0));
        s.weakCostAP = float(j["weakCostAP_"].Number(0));
        s.coolTime = float(j["coolTime_"].Number(0));
        s.castBegin = j["castBegin_"].String();
        s.castLoop = j["castLoop_"].String();
        s.castEnd = j["castEnd_"].String();
        auto it = kActions.find(s.kind);
        if (it != kActions.end()) s.action = it->second;
        if (!s.kind.empty()) skills_[s.kind] = s;
    }
}

void Game::LoadLevelUp(const std::filesystem::path& dataDir) {
    const Json all = LoadJson(dataDir / "json" / "player" / "PlayerLevelUpParam.json")["JsonPlayerParam"]["levelUpParam_"];
    for (const auto& [name, j] : all.Members())
        expEvents_[name] = {float(j["OfflineExp"].Number(0)), float(j["ConditionParam0"].Number(0)),
                            float(j["ConditionParam1"].Number(0))};
    for (int l = 1; l <= 5; ++l) {  // Level<n> only has OnlineExp: the cumulative threshold
        levelExp_[l] = float(all["Level" + std::to_string(l)]["OnlineExp"].Number(-1));
        if (levelExp_[l] < 0) throw std::runtime_error("PlayerLevelUpParam: no Level" + std::to_string(l));
    }
}

// In-match experience (PlayerLevelUpParam OfflineExp, offline play) and level-ups to PlayerJobParam Lvl<n>.
// INFERRED: Level<n> OnlineExp are cumulative thresholds and apply offline too; a level-up keeps lost HP.
void Game::AddExp(Fighter& f, const std::string& event, float times) {
    auto it = expEvents_.find(event);
    if (it == expEvents_.end() || it->second.exp <= 0 || times <= 0) return;
    if (!f.bot && !expEnabled_) return;  // scr_PlayerSetEnableGetExperience(false)
    f.exp += it->second.exp * times;
    while (f.level < 5 && f.exp >= levelExp_[f.level + 1]) {
        const float lost = f.stats.hpMax - f.hp;
        ++f.level;
        f.stats = WithItems(combat_.Stats(f.cls + "Param_", f.level), f);
        f.hp = std::max(1.0f, f.stats.hpMax - lost);
        std::printf("level up: %s Lvl%d (exp %.0f, HP %.0f/%.0f)\n", f.name.c_str(), f.level, f.exp, f.hp, f.stats.hpMax);
        if (f.bot ? botLearnOnLevel_ : playerLearnOnLevel_) LearnNext(f);  // 693C00: one attempt per level-up
        if (!f.bot) PostMission("MESSAGE_PLAYER_LEVEL_UP");
    }
}

bool Game::LearnNext(Fighter& f) {
    for (const std::string& kind : f.pattern) {
        auto it = skills_.find(kind);
        if (it == skills_.end()) continue;
        const SkillDef* s = &it->second;
        const int cat = s->button == "A" ? 0 : s->button == "B" ? 1 : s->button == "T" ? 2 : -1;
        if (cat < 0) continue;
        bool owned = false;
        for (const auto& list : f.learned)
            owned = owned || std::find(list.begin(), list.end(), s) != list.end();
        if (owned || f.learned[cat].size() >= 3) continue;
        f.learned[cat].push_back(s);
        if (!f.skill[cat]) SelectSkill(f, cat, 0);
        std::printf("skill learned: %s: %s (%s), category %c, Lvl%d\n", f.name.c_str(), s->name.c_str(), kind.c_str(),
                    "ABT"[cat], f.level);
        return true;
    }
    return false;
}

void Game::SelectSkill(Fighter& f, int cat, int index) {
    if (cat < 0 || cat > 2 || index < 0 || index >= int(f.learned[cat].size())) return;
    f.selected[cat] = index;
    f.skill[cat] = f.learned[cat][size_t(index)];
    if (!fighters_.empty() && &f == fighters_[0].get()) FireMission("curskill", SkillIdByKind(f.skill[cat]->kind));
    f.cooldown[cat] = f.recast[f.skill[cat]];
}

ClassStats Game::WithItems(ClassStats s, const Fighter& f) {
    const auto& b = f.buffs;  // equipment buffs (ApplyGear): additive fields, speed as a rate (INFERRED combination)
    s.hpMax += b.hpMax, s.apMax += b.apMax, s.damageAttack += b.attack, s.damageDefense += b.defense;
    s.magicAttack += b.magicAttack, s.magicDefense += b.magicDefense, s.guard += b.guard, s.guardMagic += b.guardMagic;
    s.constructSpeed += b.construct, s.gimmickAttack += b.gimmickAttack, s.hpRecover += b.hpRecover, s.apRecover += b.apRecover;
    s.moveSpeed *= 1 + b.moveRate;
    s.damageAttack += f.itemAttack;
    s.magicAttack += f.itemMagicAttack;
    s.damageDefense += f.itemDefense;
    s.magicDefense += f.itemMagicDefense;
    s.guard += f.itemGuard;
    s.guardMagic += f.itemGuardMagic;
    return s;
}

// 693950 (docs/NATIVE_GAPS_2026-11-08.md section 2): costAP_, or weakCostAP_ when positive for job styles 1 / 3 / 5
// (Berserker, Engineer, Sylph: SCR_JOB_STYLE_*); x the effect cost rate (6855F0) and, for team skills, the effect team
// rate (685610): their producers (buffs / equipment) are not recovered, so 1 here; x the mode / team factor (7147B0:
// the mode record's per-team UseAPRate, our apUse_).
float Game::EffectiveCost(const Fighter& f, const SkillDef& s) const {
    const bool weakStyle = f.cls == "berserker" || f.cls == "engineer" || f.cls == "sylph";
    float cost = weakStyle && s.weakCostAP > 0 ? s.weakCostAP : s.costAP;
    // Codex 693950 / 62C000: the equipment fold of BuffSeedParam UseAp (all skills) and TeamUseAp (team category),
    // then the mode / side rate, each step a float multiply in this order.
    cost *= f.buffs.useAp;
    if (s.button == "T") cost *= f.buffs.teamUseAp;
    return cost * apUse_[int(f.team)];
}

namespace {
const char* ShotSkillKind(const std::string& family, bool strong);  // below, with the shot flow
bool IsReaction(const std::string& a);
}

int Game::EnchantType(const Fighter& f) {
    if (f.enchantTime <= 0) return 1;
    if (f.enchantKind == "SKILL_M_ENCHANT_FIRE") return 2;
    if (f.enchantKind == "SKILL_M_ENCHANT_LIGHTNING") return 3;
    if (f.enchantKind == "SKILL_M_ENCHANT_WIND") return 4;
    if (f.enchantKind == "SKILL_M_ENCHANT_ICE") return 5;
    return 1;
}

bool Game::FireShot(Fighter& f, bool strong) {
    const auto sk = skills_.find(ShotSkillKind(f.shotFamily, strong));
    const float cost = sk != skills_.end() ? EffectiveCost(f, sk->second) : 0;
    std::string action = strong ? "strong_" + f.shotFamily : f.shotFamily == "ice_shot" ? "ice_shot" : f.shotFamily + "_shot";
    // Codex (native 6AF990): the Fire Ball family is fire_ball_shot while the fire status is active, otherwise
    // fire_ball_shot_weak; both report skill 12. The AP debit of the Fire Ball launch is not traced: INFERRED here
    // as the skill's effective cost when available (a weak shot without the AP still fires, free).
    if (!strong && f.shotFamily == "fire_ball" && EnchantType(f) != 2) action = "fire_ball_shot_weak";
    if (f.ap >= cost) {
        f.ap -= cost;
    } else if (strong || action != "fire_ball_shot_weak") {
        return false;
    }
    if (!f.actions->Find(action)) return false;
    StartAction(f, action);
    if (&f == &player() && sk != skills_.end()) {
        FireMission("useskill", SkillIdByKind(sk->second.kind));
        if (strong) PostMission("MESSAGE_PLAYER_MAX_CHAGE_SHOT");
    }
    return true;
}

bool Game::UseSkill(Fighter& f, int slot) {
    const SkillDef* s = f.skill[slot];
    const float cost = s ? EffectiveCost(f, *s) : 0;
    if (!s || f.cooldown[slot] > 0 || f.ap < cost) {
        if (&f == &player() && std::getenv("HW_TRACE_SKILL"))
            std::printf("skill-refused: slot %d %s cooldown %.2f ap %.0f/%.0f\n", slot, s ? s->kind.c_str() : "(none)",
                        f.cooldown[slot], f.ap, cost);
        return false;
    }
    const std::string first = !s->castBegin.empty() ? s->castBegin : s->action;
    if (first.empty() || !f.actions->Find(first)) {
        static std::set<std::string> reported;  // observable once per skill, not on every key press
        if (reported.insert(s->kind).second)
            std::fprintf(stderr, "skill %s (%s): no action available (not implemented)\n", s->name.c_str(), s->kind.c_str());
        return false;
    }
    f.ap -= cost;
    // Cast skills report their use when the cast takes effect (CastAreaSkill / SpawnRobot), after the
    // BEGIN_CASTING message: cam_TUTORIAL_01 mission01 registers its Enchant Wind use callback on that message.
    if (&f == &player() && s->castBegin.empty()) FireMission("useskill", SkillIdByKind(s->kind));
    if (&f == &player()) ++playerSkillUses_;
    if (&f == &player() && s->kind == "SKILL_C_HEALING") PostMission("MESSAGE_PLAYER_BEGIN_CASTING_HEAL");
    if (&f == &player() && s->kind.rfind("SKILL_M_ENCHANT_", 0) == 0) PostMission("MESSAGE_PLAYER_BEGIN_CASTING_ENCHANT");
    if (&f == &player() && slot == 2) {  // the team skill: begin, its charge start / end (end INFERRED: 3 s later)
        PostMission("MESSAGE_PLAYER_BEGIN_TEAM_SKILL");
        PostMission("MESSAGE_PLAYER_START_TEAM_CHARGE");
        teamChargeLeft_ = 3;
    }
    f.aiming = s->kind == "SKILL_M_PILLAR_BOMB" || s->kind == "SKILL_M_LIGHTNING_STRIKE" ||
               s->kind == "SKILL_M_WIND_TRAP" || s->kind == "SKILL_M_BLIZZARD" || s->kind == "SKILL_TEAM_M_METEOR_STORM";
    f.cursorMoved = false, f.castRelease = false, f.cursorDist = 0;
    f.cursor = AutoSpellTarget(f);
    for (size_t i = 0; i < fighters_.size(); ++i)  // enchant selection starts on the caster itself
        if (fighters_[i].get() == &f) f.enchantPick = int(i);
    f.sinceApUse = 0;
    f.cooldown[slot] = s->coolTime * f.buffs.coolRate;  // CoolTime buff (INFERRED: a recast factor)
    f.recast[s] = s->coolTime * f.buffs.coolRate;
    f.activeSkill = s;
    f.combo = 0;
    f.attackBuffer = {};
    StartAction(f, first);
    std::printf("skill: %s uses %s (%s), AP -%.0f -> %.0f, cool %.1fs\n", f.name.c_str(), s->name.c_str(),
                s->kind.c_str(), cost, f.ap, s->coolTime);
    // Cast effects (heal, enchant, walls...) and these non-cast effects are native and not implemented yet.
    static const std::set<std::string> kNativeEffect = {};
    // Timed effects with PlayerBasicParam values (INFERRED use of the literal fields):
    //   Fury: furyDuration_ 7 s, attack level furyDamageAttackLvl_ 600, furyHp/ApRecoverSpeed_ regeneration.
    //   Super Guard: superGuardDuration_ 24 s at guard level superGuardLvl_ 500 (superGuardCostAp_ unused).
    //   Rush: rushDuration_ 4.5 s at rushSpeed_ 1600 units/s, steering at rushTurnSpeed_ 265 deg/s.
    if (s->kind == "SKILL_B_FURY") {
        f.furyTime = furyDuration_;
        std::printf("buff: %s Fury %.0f s (attack level %.0f, HP %.1f/s, AP %.1f/s)\n", f.name.c_str(), furyDuration_,
                    furyDamageAttackLvl_, furyHpRecover_, furyApRecover_);
    }
    if (s->kind == "SKILL_W_SUPER_GUARD") {
        f.superGuardTime = superGuardDuration_;
        std::printf("buff: %s Super Guard %.0f s (guard level %.0f)\n", f.name.c_str(), superGuardDuration_,
                    superGuardLvl_);
    }
    if (s->kind == "SKILL_W_RUSH") f.rushTime = rushDuration_, f.rushFrom = f.pos;
    static const std::set<std::string> kAreaSpell = {"SKILL_TEAM_E_ULTIMATE_WEAPON", "SKILL_C_HEALING",
                                                     "SKILL_M_PILLAR_BOMB", "SKILL_M_LIGHTNING_STRIKE", "SKILL_M_WIND_TRAP",
                                                     "SKILL_M_BLIZZARD", "SKILL_TEAM_M_METEOR_STORM",
                                                     "SKILL_S_CYCLONE", "SKILL_M_ENCHANT_FIRE",
                                                     "SKILL_M_ENCHANT_LIGHTNING", "SKILL_M_ENCHANT_WIND",
                                                     "SKILL_M_ENCHANT_ICE", "SKILL_TEAM_C_TRANSPORT"};  // CastAreaSkill
    if ((!s->castBegin.empty() && !kAreaSpell.count(s->kind)) || kNativeEffect.count(s->kind))
        std::printf("skill: %s effect not implemented (actions only)\n", s->kind.c_str());
    return true;
}

// PLACEHOLDER automatic spell target: the nearest enemy fighter within 1500 units and 60 degrees of the caster's
// facing, else 600 units ahead. A player steers the cursor away from it during the cast loop (UpdateFighter).
XMFLOAT3 Game::AutoSpellTarget(const Fighter& f) const {
    const float fx = std::sin(f.heading), fz = std::cos(f.heading);
    XMFLOAT3 at = {f.pos.x + fx * 600, f.pos.y, f.pos.z + fz * 600};
    float best = 1500;
    for (const auto& o : fighters_) {
        if (o->team == f.team || o->state != State::Alive) continue;
        const float dx = o->pos.x - f.pos.x, dz = o->pos.z - f.pos.z, d = std::hypot(dx, dz);
        if (d < best && d > 1 && (dx * fx + dz * fz) / d > std::cos(60 * kDeg)) best = d, at = o->pos;
    }
    return at;
}

// Area spells: the cast skill's PlayerHitParam entry (matched by name, INFERRED) explodes when the cast ends.
// PLACEHOLDER target: the original steers a target circle while casting (native); here it is the nearest enemy
// fighter within 1500 units and 60 degrees of the caster's facing, else 600 units ahead, on the ground.
void Game::CastAreaSkill(Fighter& f, const SkillDef& s) {
    static const std::map<std::string, std::string> kAreaHit = {
        {"SKILL_M_PILLAR_BOMB", "H_pillar_bomb"},       {"SKILL_M_LIGHTNING_STRIKE", "H_lightning_strike"},
        {"SKILL_M_WIND_TRAP", "H_wind_trap"},           {"SKILL_M_BLIZZARD", "H_Blizzard"},
        {"SKILL_TEAM_M_METEOR_STORM", "H_meteor_storm"}};
    static const std::map<std::string, std::string> kEnchant = {
        {"SKILL_M_ENCHANT_FIRE", "enc_fire_attack"}, {"SKILL_M_ENCHANT_LIGHTNING", "enc_light_attack"},
        {"SKILL_M_ENCHANT_WIND", "enc_wind_attack"}, {"SKILL_M_ENCHANT_ICE", "enc_ice_attack"}};
    if (auto e = kEnchant.find(s.kind); e != kEnchant.end()) {
        // enchantDuration_ on an ally within enchant*SelectionRadius_ 3000. PLACEHOLDER selection (the original
        // steers a target cursor): bots give the nearest other living ally, else themselves; the player gives the
        // ally closest to its aim (the camera's forward) within 30 degrees, else itself. cam_TUTORIAL_01
        // mission01 uses both (a self-enchant for the Wind Blast, then Allan, bot 101, enchanted by aiming at him).
        Fighter* target = &f;
        const bool aimed = &f == &player();
        const bool picked = !f.bot && f.enchantPick >= 0 && size_t(f.enchantPick) < fighters_.size() &&
                            fighters_[f.enchantPick]->state == State::Alive;
        float best = aimed ? 30 * kDeg : enchantSelectionRadius_;
        for (auto& o : fighters_) {
            if (o.get() == &f || o->team != f.team || o->state != State::Alive) continue;
            const float d = std::hypot(o->pos.x - f.pos.x, o->pos.z - f.pos.z);
            if (d > enchantSelectionRadius_) continue;
            float score = d;
            if (aimed) {
                score = std::fabs(std::remainder(std::atan2(o->pos.x - f.pos.x, o->pos.z - f.pos.z) - playerAimYaw_, 6.2831853f));
            }
            if (aimed && std::getenv("HW_TRACE_ENCHANT"))
                std::printf("enchant-candidate: %s at %.0f, %.1f deg off aim\n", o->name.c_str(), d, score / kDeg);
            if (score < best) best = score, target = o.get();
        }
        if (picked) target = fighters_[f.enchantPick].get();  // the player's directional pick (self by default)
        target->enchant = e->second;
        target->enchantKind = s.kind;
        // TXCMA01111 "the effect of the Enchant Skill you cast upon yourself persists until you die!": a self-enchant
        // has no timer (cleared on death); on an ally it lasts enchantDuration_ 30 s (INFERRED split).
        const bool self = target == &f;
        target->enchantTime = self ? 1e9f : enchantDuration_;
        // scr_SetPlayerBeginEnchantCallback (native event 14) filters by element type and waits for the player's own
        // status (Codex TUTORIAL_NATIVE_FOLLOWUP 12): delivered when the player itself becomes enchanted.
        if (target == &player()) FireMission("enchant", EnchantType(*target));
        if (self) std::printf("enchant: %s gives %s %s until death\n", f.name.c_str(), target->name.c_str(), e->second.c_str());
        else std::printf("enchant: %s gives %s %s for %.0f s\n", f.name.c_str(), target->name.c_str(), e->second.c_str(),
                         enchantDuration_);
        return;
    }
    if (s.kind == "SKILL_TEAM_C_TRANSPORT") {
        // Transport (team skill): the leader and the teammates gathered within 800 (PLACEHOLDER radius) warp to a
        // tower of their team. PLACEHOLDER destination: the original leader picks it on the map; here the team's
        // tower nearest the enemy castle (cam_TUTORIAL_01 mission02 then expects the front tower gfmo_003).
        const Monument* enemyCastle = nullptr;
        for (const auto& m : monuments_)
            if (m.castle && m.owner != f.team && m.owner != Team::None) enemyCastle = &m;
        const Monument* dest = nullptr;
        float best = 1e30f;
        for (const auto& m : monuments_) {
            if (m.castle || m.owner != f.team || m.hp <= 0) continue;
            const float d = enemyCastle ? std::hypot(m.pos.x - enemyCastle->pos.x, m.pos.z - enemyCastle->pos.z) : 0;
            if (d < best) best = d, dest = &m;
        }
        XMFLOAT3 at;
        float yaw;
        if (!dest || !SpawnPoint(*dest, at, yaw, f.team)) {
            std::printf("transport: %s has no tower to go to\n", f.name.c_str());
            return;
        }
        const XMFLOAT3 from = f.pos;
        int moved = 0;
        for (auto& o : fighters_) {
            if (o->team != f.team || o->state != State::Alive || o->riding >= 0) continue;
            if (o.get() != &f && std::hypot(o->pos.x - from.x, o->pos.z - from.z) > 800) continue;
            const float ox = o.get() == &f ? 0 : float(moved % 3 - 1) * 150, oz = o.get() == &f ? 0 : -150;
            o->pos = {at.x + ox, at.y, at.z + oz}, o->vel = {}, o->heading = yaw * kDeg;
            o->home = o->pos;
            ++moved;
        }
        std::printf("transport: %s takes %d to %s\n", f.name.c_str(), moved, dest->tag.c_str());
        if (&f == &player()) PostMission("MESSAGE_PLAYER_SUCCESS_TRANSPORT");
        return;
    }
    if (s.kind == "SKILL_C_HEALING") {
        // Codex, docs/CLERIC_HEAL_RECOVERY.md: native skill 31 restores a living, injured recipient to its effective
        // max HP (wrapper 0x2B3380 passes amount 0 to 0x2B7430) and requests E_hea_hit; eligibility needs
        // 0 < HP fraction < 1 (0x6C87DF). LITERAL. PLACEHOLDER target choice: the most injured eligible ally
        // (or the caster) within healSelectionRadius_ 3000; the original selector is not fully recovered.
        Fighter* target = nullptr;
        float worst = 1;
        for (auto& o : fighters_) {
            if (o->team != f.team || o->state != State::Alive || o->robot || o->piloting >= 0) continue;
            const float frac = o->hp / std::max(1.0f, o->stats.hpMax);
            if (frac <= 0 || frac >= 1 || std::hypot(o->pos.x - f.pos.x, o->pos.z - f.pos.z) > healSelectionRadius_) continue;
            if (frac < worst) worst = frac, target = o.get();
        }
        if (!target) {
            std::printf("heal: %s finds no injured ally in range\n", f.name.c_str());
            return;
        }
        const float before = target->hp;
        target->hp = target->stats.hpMax;
        if (!effectsLoaded_) UpdateEffects(0);
        const std::string fx = effectParam_["E_hea_hit"]["effectName_"].String();
        if (!fx.empty()) SpawnEffect(fx, {target->pos.x, target->pos.y + 10, target->pos.z}, target->heading);
        std::printf("heal: %s heals %s %.1f -> %.1f\n", f.name.c_str(), target->name.c_str(), before, target->hp);
        if (&f == &player() && target != &f) ++playerHeals_, PostMission("MESSAGE_PLAYER_SUCCESS_HEAL");  // INFERRED: healing another
        return;
    }
    if (s.kind == "SKILL_S_CYCLONE") {
        // H_MiniTornado_01 (DAMAGE_CYCLONE): travels initialRate_ 400 units/s for livingTime_ 6 s along the caster's
        // facing, re-hitting each enemy every interval_ (INFERRED: the cast spawns it; frames at 30/s).
        const HitDef* tornado = combat_.Hit("H_MiniTornado_01");
        if (!tornado) return;
        Projectile p;
        const float sx = std::sin(f.heading), sz = std::cos(f.heading);
        p.pos = {f.pos.x + sx * 150, f.pos.y, f.pos.z + sz * 150};
        p.vel = {sx * tornado->speed, 0, sz * tornado->speed};
        p.life = tornado->life;
        p.hit = tornado;
        for (size_t i = 0; i < fighters_.size(); ++i)
            if (fighters_[i].get() == &f) p.owner = i;
        p.pierce = true;
        projectiles_.push_back(p);
        std::printf("skill: %s casts %s (%.0f units/s, %.0f s)\n", f.name.c_str(), tornado->name.c_str(), tornado->speed,
                    tornado->life);
        return;
    }
    auto it = kAreaHit.find(s.kind);
    const HitDef* hit = it == kAreaHit.end() ? nullptr : combat_.Hit(it->second);
    if (!hit) return;
    XMFLOAT3 at = f.cursorMoved ? f.cursor : AutoSpellTarget(f);
    f.aiming = false;
    float y;  // an aimed marker already sits on the ground it followed; the automatic target is probed from above
    if (collision_.GroundY(at.x, at.z, at.y + (f.cursorMoved ? 100.0f : 600.0f), y)) at.y = y;
    std::printf("skill: %s casts %s at (%.0f, %.0f, %.0f)%s dist %.0f\n", f.name.c_str(), hit->name.c_str(), at.x, at.y,
                at.z, f.cursorMoved ? " (aimed)" : "", std::hypot(at.x - f.pos.x, at.z - f.pos.z));
    Explode(f, *hit, at);
}

// Engineer team skill Ultimate Weapon: the giant robot (GimmickModelParam "Robot", gimmick_robot.json actions,
// grob01 model and clips). The pilot hides inside and the player's input drives the robot; its actions are reached
// through player-style aliases (stand -> WaitLoop, run -> RunLoop, attack1..7 -> Attack1..7, damage_<dir> ->
// Damage<Dir>, die -> Destroy). LITERAL: actions, hits, hp_ 3100, resistPhysics_ 0.92, resistMagic_ 0.75.
// PLACEHOLDER: summoned by the caster alone (param0_ 4 participants is not enforced offline), uses the pilot's
// levels for damage, moves at the pilot's speed (prototype param0_ 815 / param3_ 740 are unlabelled).
void Game::SpawnRobot(Fighter& pilot) {
    if (pilot.piloting >= 0) return;
    if (!robotLoaded_) {
        robotActions_.LoadFile(dataDir_ / "json" / "gimmick" / "gimmick_robot.json");
        const std::pair<const char*, const char*> alias[] = {
            {"stand", "WaitLoop"}, {"run", "RunLoop"}, {"run_begin", "RunLoop"}, {"appear_respawn", "Appear"},
            {"die", "Destroy"}, {"fall", "Fall"}, {"land", "Land"}, {"damage_front", "DamageFront"},
            {"damage_back", "DamageBack"}, {"damage_left", "DamageLeft"}, {"damage_right", "DamageRight"},
            {"reel_front", "DamageFront"}, {"reel_back", "DamageBack"}, {"reel_left", "DamageLeft"},
            {"reel_right", "DamageRight"}, {"faint", "Sway"}};
        for (const auto& [n, e] : alias) robotActions_.Alias(n, e);
        for (int i = 1; i <= 7; ++i) robotActions_.Alias("attack" + std::to_string(i), "Attack" + std::to_string(i));
        robotBres_ = LoadBres(dataDir_ / "gimmick" / "mini" / "grob01.bres");
        for (const auto& e : robotBres_.entries) {
            std::filesystem::path p(e.name);
            if (Lower(p.extension().string()) != ".rra") continue;
            Clip c = ParseClip(e.data);
            c.name = e.name;
            const std::string stem = p.stem().string();
            if (stem.find("loop") != std::string::npos || stem.find("wait") != std::string::npos)
                robotActions_.MarkLoop(stem);  // INFERRED from the clip names (no isLoop_ table for gimmicks)
            clips_.emplace(stem, std::move(c));
        }
        robotLoaded_ = true;
    }
    const BresEntry* model = robotBres_.Find("grob01.rrm");
    if (!model) throw std::runtime_error("grob01.rrm missing");
    auto r = std::make_unique<Fighter>();
    r->robot = true;
    r->team = pilot.team;
    r->bot = false;
    r->cls = "robot";
    r->name = "Robot";
    r->actions = &robotActions_;
    r->level = pilot.level;
    r->stats = pilot.stats;
    const Json proto = LoadJson(dataDir_ / "json" / "gimmick" / "GimmickModelParam.json")["JsonGimmickParam"]["prototypes_"]["Robot"];
    r->stats.hpMax = float(proto["hp_"].Number(3100));
    r->hp = r->stats.hpMax;
    r->resistPhysics = float(proto["resistPhysics_"].Number(1));
    r->resistMagic = float(proto["resistMagic_"].Number(1));
    Model m = ParseRrm(model->data);
    std::vector<std::unique_ptr<DdsImage>> keep;
    r->skinner = std::make_unique<Skinner>(m, model->data);
    if (!r->skinner->Valid()) throw std::runtime_error("grob01 is not skinned");
    r->bodyMesh = renderer_->AddModel(m, TexturesFor(m, robotBres_, keep));
    r->pos = pilot.pos;
    r->heading = pilot.heading;
    r->state = State::Alive;
    r->onGround = true;
    const int pilotIndex = int(std::find_if(fighters_.begin(), fighters_.end(),
                                            [&](const auto& p) { return p.get() == &pilot; }) - fighters_.begin());
    r->pilot = pilotIndex;
    fighters_.push_back(std::move(r));
    Fighter& robot = *fighters_.back();
    pilot.piloting = int(fighters_.size() - 1);
    StartAction(robot, "appear_respawn");
    robot.appearing = false;  // the robot's Appear is not the respawn scale-in
    SetFighterVisible(pilot, false);
    std::printf("robot: %s summons the Ultimate Weapon (HP %.0f, resist x%.2f physical / x%.2f magic)\n", pilot.name.c_str(),
                robot.hp, robot.resistPhysics, robot.resistMagic);
}

const GfxEffect* Game::EffectDef(const std::string& label) {
    if (!effectsLoaded_) UpdateEffects(0);
    auto it = effects_.find(label);
    if (it == effects_.end()) {
        std::unique_ptr<GfxEffect> fx;
        if (const BresEntry* e = effectBres_.Find("ef_" + label + ".gfx")) {
            try {
                fx = std::make_unique<GfxEffect>(GfxEffect::Parse(e->data, label));
                for (const auto& n : fx->nodes) {  // upload its textures once
                    if (!n.Has(kTextureFile) || n.cls[kTextureFile][0].s.empty()) continue;
                    const std::string& tex = n.cls[kTextureFile][0].s;
                    if (renderer_->HasFxTexture(tex)) continue;
                    if (const BresEntry* t = effectBres_.Find(tex)) renderer_->AddFxTexture(tex, ParseDds(t->data));
                }
            } catch (const std::exception& ex) {
                std::fprintf(stderr, "effect %s: %s\n", label.c_str(), ex.what());
                fx.reset();
            }
        }
        it = effects_.emplace(label, std::move(fx)).first;
    }
    return it->second.get();
}

void Game::SpawnEffect(const std::string& label, XMFLOAT3 at, float yaw, float scale, float timeScale) {
    const GfxEffect* fx = EffectDef(label);
    if (!fx) return;
    playing_.emplace_back(*fx, at, yaw, scale, timeScale, effectSeed_++ * 2654435761u);
    ++effectsSpawned_;
}

XMFLOAT3 Game::BonePoint(const Fighter& f, const std::string& bone, XMFLOAT3 trans) const {
    // As the bone-following hit volumes: trans_ in the bone's attach space, posed like the attached weapon models.
    const int joint = bone.empty() || !f.skinner ? -1 : f.skinner->JointIndex(bone);
    if (joint >= 0 && size_t(joint) < f.joints.size()) {
        const XMMATRIX world = XMMatrixRotationY(f.heading) * XMMatrixTranslation(f.pos.x, f.pos.y, f.pos.z);
        const XMMATRIX m = f.skinner->Attach(joint, f.joints[joint]) * world;
        XMFLOAT3 at;
        XMStoreFloat3(&at, XMVector3Transform(XMVectorSet(trans.x, trans.y, trans.z, 1), m));
        return at;
    }
    const float s = std::sin(f.heading), c = std::cos(f.heading);
    return {f.pos.x + trans.x * c + trans.z * s, f.pos.y + trans.y, f.pos.z - trans.x * s + trans.z * c};
}

void Game::SpawnAttachedEffect(const std::string& param, size_t fi, bool loop, const std::string& tag) {
    if (!effectsLoaded_) UpdateEffects(0);
    const Json& e = effectParam_[param];
    const std::string label = e["effectName_"].String();
    const GfxEffect* fx = label.empty() || fi >= fighters_.size() ? nullptr : EffectDef(label);
    if (!fx) return;
    const Fighter& f = *fighters_[fi];
    XMFLOAT3 trans{0, 10, 0};
    if (const auto& t = e["trans_"].Items(); t.size() == 3) trans = {float(t[0].Number()), float(t[1].Number()), float(t[2].Number())};
    const float scale = float(e["scale_"].Number(1)), timeScale = float(e["timeScale_"].Number(1));
    const std::string bone = e["boneName_"].String();
    attachedFx_.push_back({GfxInstance(*fx, BonePoint(f, bone, trans), f.heading, scale, timeScale, effectSeed_++ * 2654435761u),
                           fi, bone, f.act.Name(), label, tag, trans, scale, timeScale,
                           e["isForceErase_"].type() == Json::Type::Bool && e["isForceErase_"].Bool(), loop});
    ++effectsSpawned_;
}

// Lasting enchant glow: PlayerEffectParam E_enc_fire / _light / _wind / _ice (Senf02c, Senl02c, Senw02c, Seni02c) on the
// enchanted fighter's RightWeapon, CONSTRAIN. No action requests them, so the native status draws them: shown here
// while the enchant lasts (INFERRED from the parameter names and their bone / coordinate kind).
XMFLOAT3 Game::SweepMove(const XMFLOAT3& from, XMFLOAT3 to) const {
    // Rebuild collision policy (the native character sweep is not recovered; work/claude/snowman/EVALUATION.md):
    // horizontal motion in sub-steps of at most half the radius, each resolved against every wall set, so a run step
    // (26 units at 30 steps/s) or a blow-off (50+) cannot carry the body past a panel or into a solid block. The
    // vertical move is applied with the first sub-step; floors are resolved afterwards by the ground probe.
    const float dx = to.x - from.x, dz = to.z - from.z;
    const int n = std::clamp(int(std::ceil(std::hypot(dx, dz) / (kRadius * 0.5f))), 1, 64);
    XMFLOAT3 p = {from.x, to.y, from.z};
    for (int i = 0; i < n; ++i) {
        p.x += dx / n;
        p.z += dz / n;
        p = collision_.Slide(p, kRadius, kStepHeight, kHeight);
        if (!matchStarted_) p = barriers_.Slide(p, kRadius, kStepHeight, kHeight);  // start barriers
        for (const auto& g : gates_) p = g->collision.Slide(p, kRadius, kStepHeight, kHeight);  // closed doors
        for (const auto& m : movers_)
            if (!m->chit.empty()) p = m->collision.Slide(p, kRadius, kStepHeight, kHeight);  // raft hulls
        p = buildables_.Slide(p, kRadius, kStepHeight, kHeight);  // piles, built weapons, ladders
    }
    return p;
}

void Game::UpdateEnchantGlows() {
    static const std::map<std::string, std::string> kGlow = {
        {"SKILL_M_ENCHANT_FIRE", "E_enc_fire"}, {"SKILL_M_ENCHANT_LIGHTNING", "E_enc_light"},
        {"SKILL_M_ENCHANT_WIND", "E_enc_wind"}, {"SKILL_M_ENCHANT_ICE", "E_enc_ice"}};
    for (size_t i = 0; i < fighters_.size(); ++i) {
        Fighter& f = *fighters_[i];
        std::string want;
        if (f.enchantTime > 0 && f.state == State::Alive && f.piloting < 0)
            if (auto it = kGlow.find(f.enchantKind); it != kGlow.end()) want = it->second;
        if (want == f.enchantGlow) continue;
        const std::string tag = "glow:" + std::to_string(i);
        std::erase_if(attachedFx_, [&](const AttachedFx& a) { return a.tag == tag; });
        f.enchantGlow = want;
        if (!want.empty()) SpawnAttachedEffect(want, i, true, tag);
        std::printf("enchant glow: %s %s\n", f.name.c_str(), want.empty() ? "off" : want.c_str());
    }
}

void Game::UpdateEffects(float dt) {
    if (!effectsLoaded_) {
        effectBres_ = LoadBres(dataDir_ / "effect" / "basic_effect.bres");
        effectParam_ = LoadJson(dataDir_ / "json" / "player" / "PlayerEffectParam.json")["JsonPlayerParam"]["effectParam_"];
        effectsLoaded_ = true;
    }
    if (dt <= 0) return;
    std::vector<GfxSprite> sprites;
    for (auto& e : playing_) {
        e.Update(dt);
        e.AppendSprites(sprites);
    }
    std::erase_if(playing_, [](const GfxInstance& e) { return e.Done(); });
    for (auto& a : attachedFx_) {  // bone-following effects
        const Fighter* f = a.fighter < fighters_.size() ? fighters_[a.fighter].get() : nullptr;
        if (!f || f->state == State::Dead || (a.forceErase && f->act.Name() != a.action)) {
            a.loop = false, a.forceErase = true, a.action = "\x01";  // drop below
            continue;
        }
        a.inst.origin = BonePoint(*f, a.bone, a.trans);
        a.inst.Update(dt);
        if (a.inst.Done() && a.loop)
            if (const GfxEffect* fx = EffectDef(a.label))
                a.inst = GfxInstance(*fx, a.inst.origin, f->heading, a.scale, a.timeScale, effectSeed_++ * 2654435761u);
        a.inst.AppendSprites(sprites);
    }
    std::erase_if(attachedFx_, [](const AttachedFx& a) { return a.action == "\x01" || (a.inst.Done() && !a.loop); });
    if (static float acc = 0; std::getenv("HW_TRACE_FX") && (acc += dt) >= 1) {
        acc = 0;
        for (const auto& a : attachedFx_)
            std::printf("fx-attached: %s on %zu tag '%s' at (%.0f, %.0f, %.0f) done %d\n", a.label.c_str(), a.fighter,
                        a.tag.c_str(), a.inst.origin.x, a.inst.origin.y, a.inst.origin.z, int(a.inst.Done()));
        std::printf("fx-sprites: %zu total\n", sprites.size());
    }
    lastSprites_ = sprites.size();
    renderer_->SetSprites(std::move(sprites));
}

void Game::ReleasePilot(Fighter& robot) {
    if (robot.pilot < 0) return;
    Fighter& p = *fighters_[robot.pilot];
    p.piloting = -1;
    p.appearing = false;
    p.pos = robot.pos;
    SetFighterVisible(p, true);
    renderer_->SetMeshVisible(robot.bodyMesh, false);
    robot.pilot = -1;
    std::printf("robot: destroyed, %s climbs out\n", p.name.c_str());
}

void Game::UpdateSkillChain(Fighter& f) {
    const SkillDef* s = f.activeSkill;
    if (!s) return;
    const std::string& now = f.act.Name();
    if (IsReaction(now) && now != "land") {  // a hit (damage / reel / faint / blow-off) interrupts the skill: the cast is lost
        if (&f == &player() && !s->castBegin.empty()) PostMission("MESSAGE_PLAYER_CANCEL_CASTING_SKILL");
        f.activeSkill = nullptr;
        return;
    }
    // Loops (cast loops, *_loop) continue while the skill key keeps being pressed (ASSUMPTION: the original holds
    // the button; key repeats within 0.6 s count as held), then go to their end action.
    const bool loop = now == s->castLoop || (now.size() > 5 && now.compare(now.size() - 5, 5, "_loop") == 0);
    // Enchant casts by the player take two presses (PXCMA01121 "click the skill icon to begin casting, pick an ally
    // with directional keys, and initiate with [MOUSE1]"): the loop lasts until the second press, not while held.
    const bool twoPress = !f.bot && s->kind.rfind("SKILL_M_ENCHANT_", 0) == 0;
    if (loop && ((!twoPress && f.skillHeld <= 0) || f.castRelease)) {
        f.castRelease = false;
        const std::string end = !s->castEnd.empty() ? s->castEnd : now.substr(0, now.size() - 5) + "_end";
        if (f.actions->Find(end)) StartAction(f, end);
        else f.activeSkill = nullptr;
        if (now == s->castLoop && &f == &player()) FireMission("useskill", SkillIdByKind(s->kind));
        if (now == s->castLoop && s->kind == "SKILL_TEAM_E_ULTIMATE_WEAPON") SpawnRobot(f);
        else if (now == s->castLoop) CastAreaSkill(f, *s);
        return;
    }
    if (s->kind == "SKILL_B_DOUBLE_SPINNING") {
        // double_spinning_lv1 repeats while the key is held, lv2 after doubleSpinningChangeTime_ 1.5 s (stronger
        // H_DSpin02), then double_spinning_end on release (INFERRED order; values PlayerBasicParam).
        const bool spinning = now.rfind("double_spinning_lv", 0) == 0;
        if (spinning && f.skillHeld <= 0) {
            StartAction(f, "double_spinning_end");
        } else if (now == "double_spinning_lv1" && f.spinTime >= doubleSpinningChangeTime_ &&
                   f.actions->Find("double_spinning_lv2")) {
            StartAction(f, "double_spinning_lv2");  // lv1/lv2 loop (RemoteRepeat) until released
            std::printf("spin: %s level 2 after %.1f s\n", f.name.c_str(), f.spinTime);
        } else if (spinning && f.act.Finished()) {
            StartAction(f, now);
        } else if (!spinning && f.act.Finished()) {
            f.activeSkill = nullptr;
        }
        return;
    }
    if (s->kind == "SKILL_W_CHARGE_ATTACK") {
        // charge_attack_begin -> charge_attack_pre_lv1..lv5 while held, release -> charge_attack_exec_lv<level>
        // (H_Power00..05; lv0 if released in begin). The pre_lv clip (Wrr00ExChargeWait) loops, so the level
        // timing is native; PLACEHOLDER: one level per play of that clip.
        const bool charging = now == "charge_attack_begin" || now.rfind("charge_attack_pre_lv", 0) == 0;
        if (charging && f.skillHeld <= 0) {
            const int level = now == "charge_attack_begin" ? 0 : now.back() - '0';
            StartAction(f, "charge_attack_exec_lv" + std::to_string(level));
            std::printf("charge: %s releases level %d\n", f.name.c_str(), level);
        } else if (charging && (f.act.Finished() ||
                                (now != "charge_attack_begin" && f.act.clip() &&
                                 f.spinTime >= float(std::max(2u, f.act.clip()->frames) - 1) / 30.0f))) {
            const int level = now == "charge_attack_begin" ? 0 : now.back() - '0';
            const std::string next = "charge_attack_pre_lv" + std::to_string(std::min(level + 1, 5));
            if (next != now && f.actions->Find(next)) {
                StartAction(f, next);
                f.spinTime = 0;
                std::printf("charge: %s level %c\n", f.name.c_str(), next.back());
            }
        } else if (!charging && f.act.Finished()) {
            f.activeSkill = nullptr;
        }
        return;
    }
    if (s->kind == "SKILL_W_ROCKETMAN") {
        // rocketman_begin -> rocketman_exec (takeoff rocketmanTakeoffSpd_ 1980 up, rocketmanSpeed_ 2800 ahead for
        // rocketmanTime_ 1 s, at most rocketmanHeight_ 280 above the takeoff, gravity / rocketmanAntigravityRate_
        // 1.5) -> rocketman_end until landing -> rocketman_bomb (H_Rocket01). Values literal; flow INFERRED.
        if (now == "rocketman_begin" && f.act.Finished()) {
            StartAction(f, "rocketman_exec");
            f.rocketTime = rocketmanTime_;
            f.rocketBase = f.pos.y;
            f.vel.y = rocketmanTakeoffSpd_;
            f.onGround = false;
            f.rushFrom = f.pos;
        } else if (now == "rocketman_exec" && f.rocketTime <= 0) {
            StartAction(f, "rocketman_end");
        } else if ((now == "rocketman_exec" || now == "rocketman_end") && f.onGround && f.vel.y <= 0 &&
                   f.rocketTime < rocketmanTime_ - 0.1f) {
            StartAction(f, "rocketman_bomb");
            std::printf("rocketman: %s landed %.0f units away\n", f.name.c_str(),
                        std::hypot(f.pos.x - f.rushFrom.x, f.pos.z - f.rushFrom.z));
        } else if (now == "rocketman_bomb" && f.act.Finished()) {
            f.activeSkill = nullptr;
        }
        return;
    }
    if (s->kind == "SKILL_W_RUSH") {
        if (f.rushTime <= 0) {
            f.activeSkill = nullptr;
            std::printf("rush: %s ran %.0f units\n", f.name.c_str(),
                        std::hypot(f.pos.x - f.rushFrom.x, f.pos.z - f.rushFrom.z));
            if (now == "rush") StartAction(f, "stand");
        } else if (f.act.Finished() && (now == "rush_pre" || now == "rush")) {
            StartAction(f, "rush");
        }
        return;
    }
    if (!f.act.Finished()) return;
    // A cast loop action has no FrameEnd and reports finished after its commands run; it lasts while the key is held
    // (released / cursor limit: handled above). Before 2026-11-28 it fell through to the cast end after one frame, so
    // every held cast fired at once.
    if (now == s->castLoop && (f.skillHeld > 0 || (!f.bot && s->kind.rfind("SKILL_M_ENCHANT_", 0) == 0))) return;
    if (&f == &player() && std::getenv("HW_TRACE_CASTLOOP") && now == s->castLoop)
        std::printf("castloop: %s finished, held %.2f keyDown %d release %d\n", now.c_str(), f.skillHeld, int(f.skillKeyDown),
                    int(f.castRelease));
    if (now == s->castBegin && !s->castLoop.empty() && f.actions->Find(s->castLoop)) StartAction(f, s->castLoop);
    else if ((now == s->castBegin || now == s->castLoop) && !s->castEnd.empty() && f.actions->Find(s->castEnd)) {
        StartAction(f, s->castEnd);
        if (&f == &player()) FireMission("useskill", SkillIdByKind(s->kind));
        CastAreaSkill(f, *s);
    }
    else if (s->castBegin.empty()) {
        // Non-cast skills chain by action name (INFERRED): *_begin -> *_loop | *_exec | *_lv1, *_loop/*_exec -> *_end.
        auto stem = [&](const char* suffix) {
            const size_t n = std::strlen(suffix);
            return now.size() > n && now.compare(now.size() - n, n, suffix) == 0 ? now.substr(0, now.size() - n) : "";
        };
        std::string next;
        if (std::string b = stem("_begin"); !b.empty()) {
            for (const char* sfx : {"_loop", "_exec", "_lv1"})
                if (f.actions->Find(b + sfx)) {
                    next = b + sfx;
                    break;
                }
        } else if (std::string l = stem("_loop"); !l.empty() && f.actions->Find(l + "_end")) next = l + "_end";
        else if (std::string e = stem("_exec"); !e.empty() && f.actions->Find(e + "_end")) next = e + "_end";
        if (!next.empty()) StartAction(f, next);
        else f.activeSkill = nullptr;
    } else f.activeSkill = nullptr;  // done: normal action selection resumes
}

const ActionSet& Game::ClassActions(const std::string& cls) {
    auto it = actionSets_.find(cls);
    if (it != actionSets_.end()) return it->second;
    if (!ProfileKey(cls)) throw std::runtime_error("unknown class " + cls);
    ActionSet& set = actionSets_[cls];
    // INFERRED inheritance: the advanced classes reuse their base class's actions (sylph skills include mage
    // SKILL_M_* skills and player_sylph.json has no attack; berserker/warrior and engineer/cleric share starter gear).
    const std::string base = cls == "berserker" ? "player_warrior" : cls == "engineer" ? "player_cleric"
                           : cls == "sylph" ? "player_mage" : "";
    set.Load(dataDir_, "player_" + cls, base);
    return set;
}

std::unique_ptr<Game::Fighter> Game::BuildFighter(Team team, bool bot, const std::filesystem::path& dataDir,
                                                  const std::string& cls,
                                                  const std::map<std::string, std::string>* equipOverride,
                                                  const std::map<std::string, std::vector<std::string>>* equipBuffs) {
    auto f = std::make_unique<Fighter>();
    f->team = team;
    f->bot = bot;
    f->cls = cls;
    f->actions = &ClassActions(cls);
    f->level = bot ? 1 : playerLevel_;
    f->stats = combat_.Stats(cls + "Param_", f->level);
    f->hp = f->stats.hpMax;
    f->ap = f->stats.apMax;  // ASSUMPTION: AP starts full
    {
        // Skills (docs/NATIVE_UI_REQUESTS_1_5.md section 1). Pattern (63D470 -> A57BA0): rate_-weighted pick among
        // the class's SkillObtainingPattern records (campaign_ ones included in ordinary play), the first whose
        // cumulative rate/sum >= a random float. Native container order is not established: JSON order here.
        // PlayOptions::skillPattern forces one (tests). Initial learning (692604..6926A7): level + 1 attempts
        // (no equipment grants / extra count offline); each attempt (63D1C0) takes the first unowned pattern skill
        // whose category (button A / B / T) holds fewer than 3.
        const Json all = LoadJson(dataDir / "json" / "player" / "SkillObtainingPattern.json")["JsonPlayerParam"]
                                 [cls + "SkillObtain_"];
        const Json* pat = nullptr;
        if (!skillPattern_.empty() && all[skillPattern_].IsObject()) {
            pat = &all[skillPattern_];
        } else {
            float sum = 0;
            for (const auto& [name, p] : all.Members()) sum += float(p["rate_"].Number());
            const float r = std::uniform_real_distribution<float>(0, 1)(rng_);
            float acc = 0;
            for (const auto& [name, p] : all.Members()) {
                acc += sum > 0 ? float(p["rate_"].Number()) / sum : 0;
                if (acc >= r) {
                    pat = &p;
                    break;
                }
            }
            if (!pat && !all.Members().empty()) pat = &all.Members().back().second;
        }
        if (pat)
            for (int n = 1; n <= 9; ++n) f->pattern.push_back((*pat)["skill" + std::to_string(n) + "_"].String());
    }
    if (bot) {  // BotSetting botNames_ (English set)
        Json names = LoadJson(dataDir / "json" / "bot" / "BotSetting.json")["JsonBotSetting"]["botNames_"]["BOT_NAME_SET_0002"];
        char key[16];
        std::snprintf(key, sizeof(key), "Name%02zu", fighters_.size());
        f->name = names[key].String().empty() ? "Bot" : names[key].String();
    } else {
        f->name = "Player";
    }
    for (int i = 0; i < f->level + 1; ++i) LearnNext(*f);  // initial learning (named, for the log)

    // Character from the class's default profile (PlayerClassSetting styleProfile_) and its items
    // (ItemSeedParam DataID_<team>_<sex>): skinned body, rigid head base, hair, helmet, weapon, shield.
    Json profile = LoadJson(dataDir / "json" / "player" / "PlayerClassSetting.json")["JsonPlayerParam"]["styleProfile_"][ProfileKey(cls)];
    Json items = LoadJson(dataDir / "json" / "item" / "ItemSeedParam.json")["JsonItemParam"]["itemSeedParam_"];
    {  // the campaign / bot items (ITEM_CAM_*: mission profiles' gear) live in ItemSeedParamBOT.json
        static const Json bot = [&] {
            const Json j = LoadJson(dataDir / "json" / "item" / "ItemSeedParamBOT.json");
            for (const auto& [k, v] : j.Members())
                if (v.IsObject())
                    for (const auto& [k2, v2] : v.Members())
                        if (v2.IsObject()) return v2;  // the first object holding the item records
            return Json();
        }();
        items.Merge(bot);
    }
    const bool male = profile["SexType"].String() != "FEMALE";
    f->male = male;
    const std::string dataKey = std::string("DataID_") + (team == Team::White ? "White" : "Black") + (male ? "_Man" : "_Women");
    // Equipment: ItemSetting initialEquipment_, the first set for this job and sex whose items all exist in 1.70's
    // ItemSeedParam (several listed starter weapons, e.g. ITEM_WEPON_0005/0015/0020, were removed from the data).
    // The berserker's "shield" slot holds a second sword (EquipmentSet07). styleProfile_ items are a fallback.
    std::map<std::string, std::string> equip;  // weapon / shield / head / body -> item ID
    {
        std::string job = cls;
        for (auto& c : job) c = char(std::toupper(static_cast<unsigned char>(c)));
        const std::string sex = male ? "MALE" : "FEMALE";
        Json sets = LoadJson(dataDir / "json" / "item" / "ItemSetting.json")["JsonItemSetting"]["initialEquipment_"];
        for (const auto& [name, set] : sets.Members()) {
            if (set["job"].String() != job || set["sex"].String() != sex) continue;
            bool ok = true;
            for (const char* slot : {"weapon", "shield", "head", "body"}) {
                const std::string id = set[slot].String();
                if (!id.empty() && items[id][dataKey].String().empty()) ok = false;
            }
            if (!ok) continue;
            for (const char* slot : {"weapon", "shield", "head", "body"}) equip[slot] = set[slot].String();
            std::printf("play: %s equipment from ItemSetting %s\n", cls.c_str(), name.c_str());
            break;
        }
        if (equip.empty()) {
            equip = {{"weapon", profile["EquipWeapon"].String()}, {"shield", profile["EquipShield"].String()},
                     {"head", profile["EquipHead"].String()}, {"body", profile["EquipBody"].String()}};
        }
    }
    // Player loadout (save profile): each valid item replaces the starting set's item in its slot.
    if (equipOverride)
        for (const auto& [slot, id] : *equipOverride) {
            if (!equip.count(slot)) continue;  // accessory slots: stored, not applied yet
            std::string why = EquipError(items, cls, slot, id, dataKey);
            if (why.empty() && !PartAvailable(dataDir, items[id][dataKey].String()))
                why = "model " + items[id][dataKey].String() + " is not in Data/character";
            if (!why.empty()) {
                std::printf("play: loadout %s=%s rejected: %s\n", slot.c_str(), id.c_str(), why.c_str());
                continue;
            }
            equip[slot] = id;
            std::printf("play: loadout %s=%s (%s)\n", slot.c_str(), id.c_str(), items[id]["Name"].String().c_str());
        }
    // Equipment stats (ItemSeedParam, item level 1): weapon DamageAttackLvl / MagicDamageAttackLvl and armour
    // DamageDefenseLvl / MagicDamageDefenseLvl add to the job's levels, and shield ShieldGuardDamegeCoef /
    // ShieldGuardMagicCoef (same 50..200+ scale) to GuardLvl / GuardMagicLvl. INFERRED combination (the
    // PlayerDamageParam grids span levels 0..3000, far beyond a job's ~100).
    for (const auto& [slot, id] : equip) {
        const Json& it = items[id];
        f->itemAttack += float(it["DamageAttackLvl"].Number(0));
        f->itemMagicAttack += float(it["MagicDamageAttackLvl"].Number(0));
        f->itemDefense += float(it["DamageDefenseLvl"].Number(0));
        f->itemMagicDefense += float(it["MagicDamageDefenseLvl"].Number(0));
        f->itemGuard += float(it["ShieldGuardDamegeCoef"].Number(0));
        f->itemGuardMagic += float(it["ShieldGuardMagicCoef"].Number(0));
    }
    f->stats = WithItems(f->stats, *f);
    if (equipOverride && equipBuffs && !equipBuffs->empty()) {
        std::vector<GearPiece> gear;
        for (const auto& [slot, buffs] : *equipBuffs) {
            const auto selected = equip.find(slot);
            const auto saved = equipOverride->find(slot);
            if (selected != equip.end() && saved != equipOverride->end() && selected->second == saved->second)
                gear.push_back({selected->second, 1, buffs});
        }
        if (!gear.empty()) ApplyGear(*f, gear);
    }
    std::printf("play: %s items: attack +%.0f, magic attack +%.0f, defense +%.0f, magic defense +%.0f, "
                "guard +%.0f, magic guard +%.0f\n",
                f->name.c_str(), f->itemAttack, f->itemMagicAttack, f->itemDefense, f->itemMagicDefense,
                f->itemGuard, f->itemGuardMagic);
    auto itemData = [&](const char* slot) {
        const std::string key = std::string(slot) == "EquipWeapon" ? "weapon" : std::string(slot) == "EquipShield" ? "shield"
                              : std::string(slot) == "EquipHead" ? "head" : "body";
        std::string id = items[equip[key]][dataKey].String();
        if (id.empty()) throw std::runtime_error(std::string("no model for ") + slot + " (" + equip[key] + ")");
        return id;
    };
    auto numberOf = [](const std::string& s) { return std::stoi(s.substr(s.find_last_of('_') + 1)); };
    char hair[16], eye[16], mouth[16];
    std::snprintf(hair, sizeof(hair), "chea%03d", numberOf(profile["HairType"].String()));
    std::snprintf(eye, sizeof(eye), "ceye%03d", numberOf(profile["EyeType"].String()));
    std::snprintf(mouth, sizeof(mouth), "cmou%03d", numberOf(profile["MouthType"].String()));
    std::vector<std::unique_ptr<DdsImage>> keep;
    std::map<std::string, Bres> containers;
    auto container = [&](const std::string& id) -> Bres& {
        // cmet/chat/cful items live in cful.bres; ceye/cmou textures with the head bases in cmon.bres.
        std::string pre = id.substr(0, 4);
        std::string file = pre == "cmet" || pre == "chat" ? "cful" : pre == "ceye" || pre == "cmou" ? "cmon" : pre;
        auto it = containers.find(file);
        if (it == containers.end()) it = containers.emplace(file, LoadBres(dataDir / "character" / (file + ".bres"))).first;
        return it->second;
    };
    // An item ID names its texture; the model is the same ID with the last digit 0 (cmet011 -> cmet010.rrm).
    auto part = [&](const std::string& id, Model& model, Bytes& raw) -> std::vector<const DdsImage*> {
        Bres& b = container(id);
        const BresEntry* e = b.Find(id.substr(0, id.size() - 1) + "0.rrm");
        const BresEntry* tex = b.Find(id + ".dds");
        if (!e || !tex) throw std::runtime_error("character part missing: " + id);
        raw = e->data;
        model = ParseRrm(raw);
        keep.push_back(std::make_unique<DdsImage>(ParseDds(tex->data)));
        return std::vector<const DdsImage*>(model.materials.size(), keep.back().get());
    };
    Model body;
    Bytes bodyRaw;
    auto bodyTex = part(itemData("EquipBody"), body, bodyRaw);
    f->skinner = std::make_unique<Skinner>(body, bodyRaw);
    if (!f->skinner->Valid()) throw std::runtime_error("body is not skinned");
    f->bodyMesh = renderer_->AddModel(body, bodyTex);

    // Head base: cmon000 (male) / cmon100 (female). Its greyscale texture is tinted by the skin colour and
    // overlaid with the eye and mouth decals in the same UV space.
    {
        const std::string base = male ? "cmon000" : "cmon100";
        Model head;
        Bytes raw;
        part(base, head, raw);
        Bres& faces = container("cmon");
        const BresEntry* eyeTex = faces.Find(std::string(eye) + ".dds");
        const BresEntry* mouthTex = faces.Find(std::string(mouth) + ".dds");
        DdsImage face = ComposeFace(DecodeToBgra(*keep.back()), eyeTex ? DecodeToBgra(ParseDds(eyeTex->data)) : DdsImage{},
                                    mouthTex ? DecodeToBgra(ParseDds(mouthTex->data)) : DdsImage{});
        keep.push_back(std::make_unique<DdsImage>(std::move(face)));
        f->parts.push_back({renderer_->AddModel(head, std::vector<const DdsImage*>(head.materials.size(), keep.back().get())),
                            f->skinner->JointIndex("Head")});
    }
    const bool hasShield = !equip["shield"].empty();  // mage and sylph sets have none
    const std::string shield = hasShield ? itemData("EquipShield") : "none";
    struct Attach {
        std::string id;
        const char* joint;
    };
    std::vector<Attach> attach = {{hair, "Head"}, {itemData("EquipHead"), "Head"}, {itemData("EquipWeapon"), "RightWeapon"}};
    if (hasShield) attach.push_back({shield, "LeftWeapon"});
    for (const auto& a : attach) {
        Model m;
        Bytes raw;
        auto tex = part(a.id, m, raw);
        int joint = f->skinner->JointIndex(a.joint);
        if (joint < 0) throw std::runtime_error(std::string("missing joint ") + a.joint);
        const size_t mesh = renderer_->AddModel(m, tex);
        f->parts.push_back({mesh, joint});
        if (std::string_view(a.joint) == "RightWeapon") f->weaponMesh = mesh;
    }
    if (!monuments_.empty()) {
        const Bres& weapons = container("cwea");
        for (size_t i = 0; i < std::size(kBuildHammerModels); ++i) {
            const BresEntry* entry = weapons.Find(std::string(kBuildHammerModels[i]) + ".rrm");
            if (!entry) continue;
            const Model hammer = ParseRrm(entry->data);
            f->hammerMeshes[i] = renderer_->AddModel(hammer, TexturesFor(hammer, weapons, keep));
            renderer_->SetMeshVisible(f->hammerMeshes[i], false);
        }
    }
    std::printf("play: %s %s (%s) profile %s, body %s, head %s, hair %s, eyes %s, mouth %s, weapon %s, shield %s, "
                "HP %.0f\n", TeamName(team), cls.c_str(), f->name.c_str(), male ? "male" : "female",
                itemData("EquipBody").c_str(), itemData("EquipHead").c_str(), hair, eye, mouth,
                itemData("EquipWeapon").c_str(), shield.c_str(), f->hp);
    return f;
}

void Game::LoadMonuments(const std::string& stageName, const std::filesystem::path& dataDir) {
    Json table = LoadJson(dataDir / "json" / "stage" / (stageName + "_stage_gimmick.json"));
    const Json& arrange = table["JsonStageSetTable"]["gimmickArrangeParam_"];
    Json gimmickParam = LoadJson(dataDir / "json" / "gimmick" / "GimmickModelParam.json")["JsonGimmickParam"];
    const Json& models = gimmickParam["modelParams_"];
    const Json& prototypes = gimmickParam["prototypes_"];
    std::map<std::string, Bres> packs;
    auto pack = [&](const std::string& name) -> const Bres& {
        auto it = packs.find(name);
        if (it != packs.end()) return it->second;
        return packs.emplace(name, LoadBres(dataDir / "gimmick" / (name + ".bres"))).first->second;
    };
    size_t towerMaterials = 0, towerTextures = 0;
    for (const auto& [tag, g] : arrange.Members()) {
        const std::string& type = g["gimmickType_"].String();
        if (type != "CastleMonument" && type != "FieldMonument") continue;
        Monument m;
        m.tag = tag;
        m.castle = type == "CastleMonument";
        m.number = int(g["param0_"].Number());
        m.pos = {float(g["transX_"].Number()), float(g["transY_"].Number()), float(g["transZ_"].Number())};
        m.rotY = float(g["rotY_"].Number());
        m.dirMin = float(g["param1_"].Number());
        m.dirMax = float(g["param2_"].Number());
        m.buildPoint = float(prototypes[type]["buildPoint_"].Number(-1));
        m.buildTime = float(prototypes[type]["buildTime_"].Number(1));
        if (m.buildPoint <= 0) throw std::runtime_error("GimmickModelParam prototypes_ has no buildPoint_ for " + type);
        // SetGimmickColor from stage_setting.nut (POWER_COLOR_BLACK 0, WHITE 1, UNKNOWN 2).
        auto c = setting_.colours.find(tag);
        m.owner = c == setting_.colours.end() ? Team::None : c->second == 1 ? Team::White : c->second == 0 ? Team::Black : Team::None;
        const XMMATRIX world = XMMatrixRotationY(m.rotY * kDeg) * XMMatrixTranslation(m.pos.x, m.pos.y, m.pos.z);
        for (int i = 0; i < 2; ++i) {
            const std::string key = "modelName" + std::to_string(i) + "_";
            const std::string& name = models[type][key].String();
            const Bres& b = pack(name);
            const BresEntry* e = b.Find(name + ".rrm");
            if (!e) throw std::runtime_error("monument model missing: " + name);
            Model model = ParseRrm(e->data);
            m.radius = std::max(m.radius, 0.5f * std::max(model.boundsMax[0] - model.boundsMin[0],
                                                         model.boundsMax[2] - model.boundsMin[2]));
            // The field models share gmonA/B.DDS with the same team's castle model.
            TextureLookup shared;
            if (!m.castle) {
                const std::string& castle = models["CastleMonument"][key].String();
                shared = [&, castle](const std::string& texture) { return pack(castle).Find(texture); };
            }
            std::vector<std::unique_ptr<DdsImage>> keep;
            const auto textures = TexturesFor(model, b, keep, shared);
            if (!m.castle) {
                for (size_t j = 0; j < textures.size(); ++j) {
                    if (model.materials[j].texture.empty()) continue;
                    ++towerMaterials;
                    if (textures[j]) ++towerTextures;
                }
            }
            m.mesh[i] = renderer_->AddModel(model, textures);
            renderer_->SetMeshWorld(m.mesh[i], world);
        }
        // ASSUMPTION: a monument's durability is its buildPoint_ (castle 2700; a tower once built 1000).
        m.hp = m.castle || m.owner != Team::None ? m.buildPoint : 0;
        monuments_.push_back(m);
    }
    if (monuments_.empty()) throw std::runtime_error("stage gimmick table has no monuments");
    std::printf("play: tower textures %zu/%zu material references resolved\n", towerTextures, towerMaterials);
    // Respawn areas (RECOVERED reader 8903A2..: no, type, left, top, right, bottom, rotation, attach, option, offsety).
    const std::filesystem::path setTable = dataDir / "json" / "stage" / (stageName + "_stage_set_table.json");
    if (std::filesystem::exists(setTable)) {
        const Json areas = LoadJson(setTable)["JsonStageSetTable"]["area_"];
        int withArea = 0;
        for (auto& m : monuments_) {
            const Json& a = areas[m.tag];
            if (a.type() == Json::Type::Null) continue;
            const int type = int(a["type"].Number(0)), option = int(a["option"].Number(0));
            const float l = float(a["left"].Number(0)), t = float(a["top"].Number(0)), r = float(a["right"].Number(0)),
                        b = float(a["bottom"].Number(0));
            m.areaShape = type == 1 && option == 0 ? 1 : type == 2 ? 0 : -1;  // A74390 shapes used by 712BD0
            if (m.areaShape < 0) continue;
            m.areaX = 0.5f * (l + r), m.areaZ = 0.5f * (t + b);
            m.areaY = a["attach"].Number(0) != 0 ? float(a["offsety"].Number(0)) : 0.0f;
            m.areaR = 0.5f * std::fabs(r - l);
            m.areaHalfX = 0.5f * std::fabs(r - l), m.areaHalfZ = 0.5f * std::fabs(b - t);
            m.areaAngle = -float(a["rotation"].Number(0)) * kDeg;
            ++withArea;
        }
        std::printf("play: %d of %zu monuments have a respawn area (StageSetTable area_)\n", withArea, monuments_.size());
    }
}

void Game::LoadStartBarriers(const std::string& stageName, const std::filesystem::path& dataDir) {
    // KeepOut / KeepOutChit gimmicks (start_00x) seal the castles until the match starts
    // (gimmick_keep_out "start" shows the gbar01 barricade and enables chit#0; "break"/"disable_chit" remove it).
    Json table = LoadJson(dataDir / "json" / "stage" / (stageName + "_stage_gimmick.json"));
    Bres gbar = LoadBres(dataDir / "gimmick" / "gbar01.bres");
    const BresEntry* model = gbar.Find("gbar01.rrm");
    const BresEntry* chit = gbar.Find("gbar01_Chit.ccp");          // KeepOut: barricade (inferred; no collisionName_)
    const BresEntry* fort = gbar.Find("fortstart_chit.ccp");       // KeepOutChit: GimmickModelParam collisionName0_
    if (!model || !chit || !fort) throw std::runtime_error("gbar01.bres is missing a barrier asset");
    Model barricade = ParseRrm(model->data);
    std::vector<std::unique_ptr<DdsImage>> keep;
    for (const auto& [tag, g] : table["JsonStageSetTable"]["gimmickArrangeParam_"].Members()) {
        const std::string& type = g["gimmickType_"].String();
        if (type != "KeepOut" && type != "KeepOutChit") continue;
        const XMMATRIX world = XMMatrixRotationY(float(g["rotY_"].Number()) * kDeg) *
                               XMMatrixTranslation(float(g["transX_"].Number()), float(g["transY_"].Number()),
                                                   float(g["transZ_"].Number()));
        barriers_.AddCcp(type == "KeepOutChit" ? fort->data : chit->data, world);
        size_t mesh = renderer_->AddModel(barricade, TexturesFor(barricade, gbar, keep));
        renderer_->SetMeshWorld(mesh, world);
        barrierMeshes_.push_back(mesh);
    }
    barriers_.Build();
    std::printf("play: %zu start barriers (%zu collision triangles)\n", barrierMeshes_.size(), barriers_.TriangleCount());
}

void Game::LoadStageGimmicks(const Bres& stage, const std::string& stageName, const std::filesystem::path& dataDir) {
    // Every other placement in <stage>_stage_gimmick.json, with its model from GimmickModelParam:
    //  - buildable types (complete / broken / materials models: Ballista, Cannon, Ladder, BatteringRam) show the
    //    complete model if stage_setting.nut marks them COMPLETE, otherwise the materials pile (PutMaterials);
    //    collisionName1_ is the complete model's, collisionName0_ the materials pile's;
    //  - other types show model 0 with collisionName0_; entries with firstModelName_ show that model.
    // Not yet: gimmick animations (gates, bridges, flags) and behaviour. Gate collision follows the door bone in
    // the original, so gates are drawn without collision for now.
    Json table = LoadJson(dataDir / "json" / "stage" / (stageName + "_stage_gimmick.json"));
    Json gimmickParam = LoadJson(dataDir / "json" / "gimmick" / "GimmickModelParam.json")["JsonGimmickParam"];
    const Json& params = gimmickParam["modelParams_"];
    const Json& prototypes = gimmickParam["prototypes_"];
    std::vector<std::string> complete;  // SetGimmickBuild(tag, RULE_BUILDING_STATE_COMPLETE = 0)
    for (const auto& [tag, state] : setting_.builds)
        if (state == 0) complete.push_back(tag);
    std::map<std::string, Bres> bres;
    auto container = [&](const std::string& name) -> Bres* {
        auto it = bres.find(Lower(name));
        if (it != bres.end()) return &it->second;
        std::filesystem::path p = dataDir / "gimmick" / (name + ".bres");
        if (!std::filesystem::exists(p)) return nullptr;
        return &bres.emplace(Lower(name), LoadBres(p)).first->second;
    };
    // Shared gimmick textures: the stage's own BRES, its gStageGimmickFileList (stage_setting.nut, e.g.
    // gall01.bres holds gcat.dds for cannons and ballistas), then, on a miss, every Data/gimmick container.
    const std::vector<std::string>& sharedFiles = setting_.gimmickFiles;
    std::map<std::string, std::pair<const Bres*, const BresEntry*>> textureIndex;
    bool indexedAll = false;
    TextureLookup shared = [&](const std::string& dds) -> const BresEntry* {
        if (const BresEntry* e = stage.Find(dds)) return e;
        for (const auto& f : sharedFiles)
            if (Bres* sb = container(f))
                if (const BresEntry* e = sb->Find(dds)) return e;
        if (!indexedAll) {
            indexedAll = true;
            for (const auto& p : std::filesystem::directory_iterator(dataDir / "gimmick")) {
                if (p.path().extension() != ".bres") continue;
                Bres* gb = container(p.path().stem().string());
                for (const auto& e : gb->entries)
                    if (Lower(std::filesystem::path(e.name).extension().string()) == ".dds")
                        textureIndex.emplace(Lower(e.name), std::make_pair(gb, &e));
            }
        }
        auto it = textureIndex.find(Lower(dds));
        if (it != textureIndex.end()) return it->second.second;
        // Stage textures borrowed across stages carry the stage code (sforA bone bridges use sdar_bone_col_*.dds).
        const std::string low = Lower(dds);
        if (low.size() > 5 && low[0] == 's' && low[4] == '_') {
            for (const auto& p : std::filesystem::directory_iterator(dataDir / "stage" / "mini")) {
                std::string stem = Lower(p.path().stem().string());
                if (stem.size() != 5 || stem.compare(0, 4, low, 0, 4) != 0) continue;
                auto sit = bres.find("stage:" + stem);
                if (sit == bres.end()) sit = bres.emplace("stage:" + stem, LoadBres(p.path())).first;
                if (const BresEntry* e = sit->second.Find(dds)) return e;
            }
        }
        return nullptr;
    };
    std::vector<std::unique_ptr<DdsImage>> keep;
    size_t shown = 0, withCollision = 0, untextured = 0;
    const std::string skip[] = {"CastleMonument", "FieldMonument", "KeepOut", "KeepOutChit", "RaftHarbor"};
    for (const auto& [tag, g] : table["JsonStageSetTable"]["gimmickArrangeParam_"].Members()) {
        const std::string& type = g["gimmickType_"].String();
        if (std::find(std::begin(skip), std::end(skip), type) != std::end(skip)) continue;
        const Json& p = params[type];
        std::string modelName, collisionName;
        if (type.empty()) {
            modelName = g["firstModelName_"].String();
        } else if (!p["modelName2_"].String().empty()) {  // buildable: complete, broken, materials
            bool done = std::find(complete.begin(), complete.end(), tag) != complete.end();
            modelName = p[done ? "modelName0_" : "modelName2_"].String();
            collisionName = p[done ? "collisionName1_" : "collisionName0_"].String();
        } else {
            modelName = p["modelName0_"].String();
            if (p["prototypeName_"].String() != "CastleGate") collisionName = p["collisionName0_"].String();
            // Fish: param5_ picks the model (gseaAfis01/02/04/05 = modelName0_..3_; every placement's model id matches
            // its tag, e.g. gseaAfis04_001 param5_ 2).
            if (type == "Fish") {
                const std::string alt = p["modelName" + std::to_string(int(g["param5_"].Number(0))) + "_"].String();
                if (!alt.empty()) modelName = alt;
            }
            // CircuitDamage: the dark family (param9_ 1, sdarB) is gdarBspiketail01 = modelName1_ (INFERRED from the
            // model names; the sea family keeps modelName0_ gseaBspiketail01).
            if (type == "CircuitDamage" && g["param9_"].Number(0) == 1 && !p["modelName1_"].String().empty())
                modelName = p["modelName1_"].String();
        }
        if (modelName.empty()) continue;
        Bres* b = container(modelName);
        const BresEntry* model = b ? b->Find(modelName + ".rrm") : nullptr;
        if (!model) {
            std::printf("  gimmick %s: model %s not found\n", tag.c_str(), modelName.c_str());
            continue;
        }
        const XMMATRIX world = XMMatrixRotationY(float(g["rotY_"].Number()) * kDeg) *
                               XMMatrixTranslation(float(g["transX_"].Number()), float(g["transY_"].Number()),
                                                   float(g["transZ_"].Number()));
        Model m = ParseRrm(model->data);
        auto textures = TexturesFor(m, *b, keep, shared);
        for (size_t i = 0; i < textures.size(); ++i)
            if (!textures[i] && !m.materials[i].texture.empty()) {
                ++untextured;
                std::printf("  gimmick %s: texture %s not found\n", tag.c_str(), m.materials[i].texture.c_str());
            }
        size_t mesh = renderer_->AddModel(m, textures);
        renderer_->SetMeshWorld(mesh, world);
        ++shown;
        if (type == "CircuitDamage") {
            // RECOVERED (docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md, A25420 / 584F29 / 589CD0): param9_ family
            // (0 sea: gseaB_circpath%02d, six legs, durations param0_..5_; 1 dark: gdarB_circpath%02d, four legs,
            // param0_..3_), param8_ first leg, numbered paths cycle within their block; the wait is chosen by the
            // upcoming path: sea param6_ before the configured first leg, param7_ before the others; dark param7_.
            // INFERRED: movement starts without a wait; the hit is always enabled (the timed collision enable at
            // 58750E / 587668 is not integrated); the run_loop animation is not played (static model).
            const bool dark = g["param9_"].Number(0) == 1;
            const int n = dark ? 4 : 6, start = int(g["param8_"].Number(1)), base = ((start - 1) / n) * n + 1;
            auto mv = std::make_unique<PathMover>();
            mv->tag = tag, mv->type = type, mv->mesh = mesh;
            std::string chain, missing;
            for (int k = 0; k < n; ++k) {
                const int id = base + (start - base + k) % n;
                char name[32];
                std::snprintf(name, sizeof name, dark ? "gdarB_circpath%02d" : "gseaB_circpath%02d", id);
                size_t idx = 0;
                if (!FindPath(name, &idx)) {
                    missing = name;
                    break;
                }
                const StagePath& sp = stagePaths_[idx];
                const float duration = float(g["param" + std::to_string((id - 1) % n) + "_"].Number(0));
                const float length = float(sp.points.size() - 1) * sp.spacing + sp.lastSegment;
                mv->legs.push_back(idx);
                mv->legSpeed.push_back(duration > 0 ? length / duration : 0);
                mv->legWaits.push_back(float(g[!dark && id == start ? "param6_" : "param7_"].Number(0)));
                chain += (chain.empty() ? "" : " -> ") + std::string(name);
            }
            if (!missing.empty() || mv->legs.empty()) {
                std::printf("  gimmick %s: no stage path %s (static)\n", tag.c_str(), missing.c_str());
            } else {
                mv->speed = mv->legSpeed[0];
                PathPose(stagePaths_[mv->legs[0]], 0, mv->pos, mv->heading);
                std::printf("  path mover CircuitDamage %s on %s, speeds", tag.c_str(), chain.c_str());
                for (float v : mv->legSpeed) std::printf(" %.0f", v);
                std::printf(", waits");
                for (float w : mv->legWaits) std::printf(" %.1f", w);
                std::printf(", at (%.0f, %.0f, %.0f)\n", mv->pos.x, mv->pos.y, mv->pos.z);
                movers_.push_back(std::move(mv));
            }
        }
        if (type == "Fish" || type == "Raft") {
            // Placed by a stage path, not by transX_ (the placements have none). Fish: the path named after the tag,
            // looped at param0_ units/s (RECOVERED: param0 is fed directly to the follower speed). Raft: starts on
            // glig_raftpath<param8_> (RECOVERED: param8 = initial numbered leg).
            char rname[32];
            std::snprintf(rname, sizeof rname, "glig_raftpath%02d", int(g["param8_"].Number(1)));
            size_t first = 0;
            if (FindPath(type == "Fish" ? tag : std::string(rname), &first)) {
                auto mv = std::make_unique<PathMover>();
                mv->tag = tag, mv->type = type, mv->mesh = mesh;
                mv->legs.push_back(first);
                if (type == "Fish") {
                    mv->speed = float(g["param0_"].Number(300));
                    mv->legWaits.push_back(0);
                } else {
                    auto number = [&](size_t i) { return std::atoi(stagePaths_[i].name.c_str() + 13); };
                    size_t raftPaths = 0, other = SIZE_MAX;
                    for (size_t i = 0; i < stagePaths_.size(); ++i)
                        if (stagePaths_[i].name.rfind("glig_raftpath", 0) == 0) {
                            ++raftPaths;
                            if (i != first) other = i;
                        }
                    // A/B layout (exactly paths 01 and 02): RECOVERED traversal 01 -> 02 -> 01 by number, independent
                    // of where the paths end; param0_/param1_ = path 01/02 travel seconds, param6_ = dock wait.
                    // param9_ is bound but unread by the recovered reader. param7_ (gligA/gligB file) is implied here:
                    // a stage ships only its own .gpt.
                    const bool ab = raftPaths == 2 && other != SIZE_MAX && number(first) + number(other) == 3;
                    if (ab) {
                        mv->timed = true;
                        mv->legs.push_back(other);
                        for (size_t l : mv->legs) {
                            mv->legTravel.push_back(float(g[number(l) == 1 ? "param0_" : "param1_"].Number(30)));
                            mv->legWaits.push_back(float(g["param6_"].Number(5)));
                        }
                    }
                    auto joins = [&](size_t a, size_t b) {
                        const auto& e = stagePaths_[a].points.back();
                        const auto& s = stagePaths_[b].points.front();
                        return std::hypot(e.x - s.x, e.z - s.z) < 300;
                    };
                    while (!ab && mv->legs.size() < 16) {
                        const size_t cur = mv->legs.back();
                        size_t next = SIZE_MAX;
                        for (size_t i = 0; i < stagePaths_.size(); ++i) {
                            if (stagePaths_[i].name.rfind("glig_raftpath", 0) != 0 || !joins(cur, i)) continue;
                            if (number(i) == number(cur) + 1) { next = i; break; }
                            if (next == SIZE_MAX) next = i;
                        }
                        if (next == SIZE_MAX || next == mv->legs.front()) break;
                        mv->legs.push_back(next);
                    }
                    // P/Q layouts (4 / 6 paths, per-leg pairs param0_/1_, 2_/3_, 4_/5_): NOT RECOVERED - the recovered
                    // reader is two-leg only. INFERRED chaining by path endpoints (number + 1 first), the first of a
                    // pair taken as the harbor wait, ESTIMATE cruise 600 units/s; param9_ 1 starts half a chain later.
                    int pairs = 0;
                    while (pairs < 3 && g["param" + std::to_string(2 * pairs) + "_"].type() != Json::Type::Null) ++pairs;
                    for (size_t l : (ab ? std::vector<size_t>{} : mv->legs)) {
                        const int k = pairs ? ((number(l) % 10) - 1 + pairs) % pairs : 0;
                        mv->legWaits.push_back(float(g["param" + std::to_string(2 * k) + "_"].Number(20)));
                    }
                    mv->speed = ab ? 0 : 600;
                    // INFERRED: the boat starts in its dock wait (the recovered order of wait vs. first travel is not
                    // stated).
                    mv->wait = mv->legWaits[0];
                    if (!ab && g["param9_"].Number(0) == 1 && mv->legs.size() > 1) {
                        mv->leg = mv->legs.size() / 2;
                        mv->wait = mv->legWaits[mv->leg];
                    }
                    for (int i = 0; i < 3 && !collisionName.empty(); ++i) {
                        Bres* cb = container(p["modelName" + std::to_string(i) + "_"].String());
                        if (const BresEntry* ce = cb ? cb->Find(collisionName) : nullptr) {
                            mv->chit = ce->data;
                            ++withCollision;  // counted with the stage gimmicks: the hull collides, it just moves
                            break;
                        }
                    }
                    collisionName.clear();  // moves with the boat (mv->collision), not in the static stage set
                }
                PathPose(stagePaths_[mv->legs[mv->leg]], 0, mv->pos, mv->heading);
                std::string chain;
                for (size_t l : mv->legs) chain += (chain.empty() ? "" : " -> ") + stagePaths_[l].name;
                std::string rate = "speed " + std::to_string(int(std::lround(mv->speed)));
                if (mv->timed) {
                    rate = "travel";
                    for (float tr : mv->legTravel) rate += " " + std::to_string(int(tr)) + "s";
                    rate += ", dock wait " + std::to_string(int(mv->legWaits[0])) + "s";
                }
                std::printf("  path mover %s %s on %s (%zu points%s), %s%s, at (%.0f, %.0f, %.0f)\n", type.c_str(),
                            tag.c_str(), chain.c_str(), stagePaths_[first].points.size(),
                            stagePaths_[first].loop ? ", loop" : "", rate.c_str(),
                            mv->chit.empty() ? "" : ", moving collision", mv->pos.x, mv->pos.y, mv->pos.z);
                movers_.push_back(std::move(mv));
            } else {  // no path and no transX_: hidden rather than drawn at the origin (sseaA gseaAfis01_006)
                std::printf("  gimmick %s: no stage path %s (hidden)\n", tag.c_str(), type == "Fish" ? tag.c_str() : rname);
                renderer_->SetMeshVisible(mesh, false);
                collisionName.clear();
            }
        }
        if (type == "Cannon" || type == "Ballista" || type == "BatteringRam" || type == "Ladder") {
            // Siege weapon: built placements can be mounted; materials piles are built with the gimmick key
            // (prototypes_ buildPoint_), then swap to the complete model (modelName0_, created hidden here).
            Siege sg{type, tag, {float(g["transX_"].Number()), float(g["transY_"].Number()), float(g["transZ_"].Number())},
                     float(g["rotY_"].Number()) * kDeg};
            sg.built = modelName == p["modelName0_"].String();
            sg.buildPoint = float(prototypes[p["prototypeName_"].String().empty() ? type : p["prototypeName_"].String()]
                                            ["buildPoint_"].Number(0));
            if (sg.buildPoint <= 0) sg.buildPoint = float(prototypes[type]["buildPoint_"].Number(0));
            {
                const Json& proto = prototypes[p["prototypeName_"].String().empty() ? type : p["prototypeName_"].String()];
                sg.hpMax = float(proto["hp_"].Number(prototypes[type]["hp_"].Number(sg.buildPoint)));
                sg.hp = sg.built ? sg.hpMax : 0;
                sg.team = tag.rfind("W", 0) == 0 ? Team::White : tag.rfind("B", 0) == 0 ? Team::Black : Team::None;
            }
            (sg.built ? sg.meshBuilt : sg.meshMaterials) = mesh;
            if (!sg.built) {
                const std::string doneName = p["modelName0_"].String();
                if (Bres* db = container(doneName); db && db->Find(doneName + ".rrm")) {
                    Model dm = ParseRrm(db->Find(doneName + ".rrm")->data);
                    sg.meshBuilt = renderer_->AddModel(dm, TexturesFor(dm, *db, keep, shared));
                    renderer_->SetMeshWorld(sg.meshBuilt, world);
                    renderer_->SetMeshVisible(sg.meshBuilt, false);
                }
            }
            // gimmick_ladder: PutMaterials enables chit#0 (the pile), Appear ends with chit#0 off and chit#1 (the
            // ladder) on; the same slots are used for every buildable here. They live in buildables_.
            for (int c = 0; c < 2; ++c) {
                const std::string name = p["collisionName" + std::to_string(c) + "_"].String();
                for (int i = 0; i < 3 && !name.empty(); ++i) {
                    Bres* cb = container(p["modelName" + std::to_string(i) + "_"].String());
                    if (const BresEntry* ce = cb ? cb->Find(name) : nullptr) {
                        (c ? sg.chitBuilt : sg.chitMaterials) = ce->data;
                        break;
                    }
                }
            }
            XMStoreFloat4x4(&sg.world, world);
            if (!sg.chitMaterials.empty() || !sg.chitBuilt.empty()) ++withCollision;
            collisionName.clear();
            std::printf("  siege %s %s at (%.0f, %.0f, %.0f)%s\n", sg.type.c_str(), sg.tag.c_str(), sg.pos.x, sg.pos.y,
                        sg.pos.z, sg.built ? " built" : " materials");
            siege_.push_back(sg);
        }
        if (p["prototypeName_"].String() == "CastleGate") {
            auto gate = std::make_unique<Gate>();
            gate->team = type == "CastleGateWhite" ? Team::White : Team::Black;
            gate->mesh = mesh;
            gate->skin = std::make_unique<Skinner>(m, model->data);
            const BresEntry* clip = b->Find(modelName + "_000_open.rra");
            const BresEntry* chit = b->Find(p["collisionName0_"].String());
            if (!chit) {  // ggat02 shares ggat01_chit.ccp
                Bres* white = container("ggat01");
                chit = white ? white->Find(p["collisionName0_"].String()) : nullptr;
            }
            if (gate->skin->Valid() && clip && chit) {
                const Json& proto = prototypes[p["prototypeName_"].String()];
                gate->hp = gate->hpMax = float(proto["hp_"].Number(gate->hp));
                gate->resist = float(proto["resistPhysics_"].Number(gate->resist));
                gate->radius = 0.5f * std::max(m.boundsMax[0] - m.boundsMin[0], m.boundsMax[2] - m.boundsMin[2]);
                const std::string brokenName = p["modelName1_"].String();
                Bres* bb = brokenName.empty() ? nullptr : container(brokenName);
                if (const BresEntry* be = bb ? bb->Find(brokenName + ".rrm") : nullptr) {
                    Model bm = ParseRrm(be->data);
                    gate->brokenMesh = renderer_->AddModel(bm, TexturesFor(bm, *bb, keep, shared));
                    renderer_->SetMeshWorld(gate->brokenMesh, world);
                    renderer_->SetMeshVisible(gate->brokenMesh, false);
                }
                gate->clip = ParseClip(clip->data);
                gate->chit = chit->data;
                XMStoreFloat4x4(&gate->world, world);
                gate->pos = {float(g["transX_"].Number()), float(g["transY_"].Number()), float(g["transZ_"].Number())};
                gates_.push_back(std::move(gate));
            }
            continue;
        }
        if (!collisionName.empty()) {
            // The collision file sits in one of the type's model containers (e.g. gbal01m_chit.ccp in gbal01m.bres).
            for (int i = 0; i < 3; ++i) {
                Bres* cb = container(p["modelName" + std::to_string(i) + "_"].String());
                const BresEntry* ce = cb ? cb->Find(collisionName) : nullptr;
                if (!ce) continue;
                collision_.AddCcp(ce->data, world);
                ++withCollision;
                break;
            }
        }
    }
    collision_.Build();
    RebuildBuildables();
    std::printf("play: %zu stage gimmicks drawn, %zu with collision, %zu built by the stage script, %zu gates, "
                "%zu untextured materials\n", shown, withCollision, complete.size(), gates_.size(), untextured);
    UpdateGates(0);  // initial closed pose and door collision
    UpdateMovers(0);
}

std::vector<Game::StagePath> Game::ParseGpt(const Bytes& d) {
    auto u32 = [&](size_t o) {
        if (o + 4 > d.size()) throw std::runtime_error(".gpt: truncated");
        uint32_t v;
        std::memcpy(&v, d.data() + o, 4);
        return v;
    };
    auto f32 = [&](size_t o) {
        const uint32_t v = u32(o);
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    };
    const uint32_t count = u32(0);
    if (count > 4096 || 4 + size_t(count) * 52 > d.size()) throw std::runtime_error(".gpt: bad record count");
    std::vector<StagePath> out;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t r = 4 + size_t(i) * 52;
        StagePath p;
        p.name.assign(reinterpret_cast<const char*>(d.data() + r), strnlen(reinterpret_cast<const char*>(d.data() + r), 20));
        const uint32_t n = u32(r + 32), loop = u32(r + 36), off = u32(r + 40);
        p.loop = loop != 0, p.spacing = f32(r + 44), p.lastSegment = f32(r + 48);
        if (n < 2 || off + size_t(n) * 12 > d.size()) throw std::runtime_error(".gpt: path " + p.name + " out of range");
        for (uint32_t k = 0; k < n; ++k) p.points.push_back({f32(off + 12 * k), f32(off + 12 * k + 4), f32(off + 12 * k + 8)});
        out.push_back(std::move(p));
    }
    return out;
}

const Game::StagePath* Game::FindPath(const std::string& name, size_t* index) const {
    for (size_t i = 0; i < stagePaths_.size(); ++i)
        if (Lower(stagePaths_[i].name) == Lower(name)) {
            if (index) *index = i;
            return &stagePaths_[i];
        }
    return nullptr;
}

float Game::PathLength(const StagePath& p) {
    float len = 0;
    for (size_t i = 1; i < p.points.size(); ++i) {
        const auto &a = p.points[i - 1], &b = p.points[i];
        len += std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
    }
    return len;
}

void Game::DebugRouteReport() const {
    for (Team team : {Team::White, Team::Black}) {
        const Monument* home = nullptr;
        for (const auto& m : monuments_)
            if (m.castle && m.owner == team) home = &m;
        if (!home) continue;
        auto report = [&](const std::string& what, XMFLOAT3 to) {
            std::vector<int> ids;
            const auto pts = GraphRoute(home->pos, to, team, &ids);
            float len = 0;
            for (size_t i = 1; i < pts.size(); ++i) len += std::hypot(pts[i].x - pts[i - 1].x, pts[i].z - pts[i - 1].z);
            std::string list;
            for (int id : ids) list += (list.empty() ? "" : ",") + std::to_string(id);
            std::printf("route %s %s -> %s: %zu nodes, %.0f units [%s]\n", TeamName(team), home->tag.c_str(),
                        what.c_str(), ids.size(), len, ids.empty() ? "unreachable" : list.c_str());
        };
        for (const auto& m : monuments_)
            if (!m.castle) report(m.tag, m.pos);
        for (const auto& g : gates_)
            if (g->team != team) report(std::string("gate ") + TeamName(g->team), g->pos);
    }
}

std::vector<XMFLOAT3> Game::GraphRoute(XMFLOAT3 from, XMFLOAT3 to, Team team, std::vector<int>* nodes) const {
    const int native = team == Team::White ? 1 : 0;  // executable team ids: 0 Black, 1 White (FINDINGS.md 13b)
    const std::vector<int> ids = graph_.Route(from, to, native);
    if (nodes) *nodes = ids;
    std::vector<XMFLOAT3> out;
    for (int id : ids) out.push_back(graph_.NodeAt(id).pos);
    return out;
}

void Game::PathPose(const StagePath& p, float s, XMFLOAT3& pos, float& heading) {
    pos = p.points.back();
    for (size_t i = 1; i < p.points.size(); ++i) {
        const auto &a = p.points[i - 1], &b = p.points[i];
        const float seg = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
        if (seg > 0.01f) heading = std::atan2(b.x - a.x, b.z - a.z);
        if (s <= seg || i + 1 == p.points.size()) {
            const float t = seg > 0.01f ? std::clamp(s / seg, 0.0f, 1.0f) : 0.0f;
            pos = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
            return;
        }
        s -= seg;
    }
}

void Game::UpdateMovers(float dt) {
    for (auto& m : movers_) {
        const XMFLOAT3 before = m->pos;
        const float headingBefore = m->heading;
        if (m->wait > 0) {
            m->wait -= dt;
        } else if (m->timed) {  // A/B raft: travel time T, 2 s ramps (native time step / sampling may differ)
            const StagePath& p = stagePaths_[m->legs[m->leg]];
            const float T = std::max(m->legTravel[m->leg], 4.0f);
            const float L = float(p.points.size() - 2) * p.spacing + p.lastSegment;
            const float v = L / (T - 2);
            m->t += dt;
            const float t = std::min(m->t, T);
            m->speed = t < 2 ? v * t / 2 : t > T - 2 ? v * (T - t) / 2 : v;
            m->s = t < 2 ? v * t * t / 4 : t > T - 2 ? L - v * (T - t) * (T - t) / 4 : v + v * (t - 2);
            if (m->t >= T) {
                m->leg = (m->leg + 1) % m->legs.size();
                m->s = m->t = 0;
                m->wait = m->legWaits[m->leg];
                std::printf("path mover %s: arrived, next %s after %.0f s\n", m->tag.c_str(),
                            stagePaths_[m->legs[m->leg]].name.c_str(), m->wait);
            }
        } else {
            if (!m->legSpeed.empty()) m->speed = m->legSpeed[m->leg];
            m->s += m->speed * dt;
            const StagePath& p = stagePaths_[m->legs[m->leg]];
            const float len = PathLength(p);
            if (m->s >= len) {
                if (p.loop) {
                    m->s = std::fmod(m->s, std::max(len, 1.0f));
                } else {
                    m->leg = (m->leg + 1) % m->legs.size();
                    m->s = 0;
                    m->wait = m->legWaits[m->leg];
                    std::printf("path mover %s: arrived, next %s after %.0f s\n", m->tag.c_str(),
                                stagePaths_[m->legs[m->leg]].name.c_str(), m->wait);
                }
            }
        }
        PathPose(stagePaths_[m->legs[m->leg]], m->s, m->pos, m->heading);
        const XMMATRIX world = XMMatrixRotationY(m->heading) * XMMatrixTranslation(m->pos.x, m->pos.y, m->pos.z);
        renderer_->SetMeshWorld(m->mesh, world);
        if (m->type == "CircuitDamage") {
            if (!m->hit) m->hit = combat_.Hit("H_Circuit_Damage");
            if (!m->hit) continue;
            // Collision enable (RECOVERED, hazard update 58750E..58766F / 585432..5854B9; work/claude/
            // extract_20261110/FINDINGS.md section 5): the hit is switched on once the leg clock reaches 5/60 s and off
            // when the leg ends, so it is harmless during the param6_ / param7_ waits.
            const bool on = m->wait <= 0 && m->speed > 0 && m->s / m->speed >= 5.0f / 60;
            if (on != m->hitOn) {
                m->hitOn = on;
                std::printf("path mover %s: hit %s\n", m->tag.c_str(), on ? "enabled" : "disabled");
            }
            if (!on) continue;  // an inactive hit is not updated, so its repeat counters freeze (353AC7 / 3545D7)
            // Per-target repeat counters: 2 x (interval_ & 255) = 180, decremented by 348DB0 in both manager passes of
            // each main step (354530 then 353820), i.e. 2 per step = 90 steps (RECOVERED static, FINDINGS.md
            // section 4). Stock PC 1.70 steps at GameSetting framePerSec = 30 (constructor 85BCD0, read by SetFps
            // 2A57431; FINDINGS.md section 18), so 60 decrements/s = 90 steps = 3 s. (Revival's LauncherDll fps60 hook
            // runs 60 steps/s with patched tick code; that is not stock behaviour.)
            m->ticks += dt * 60;
            const int whole = int(m->ticks);
            m->ticks -= float(whole);
            for (auto& [who, left] : m->repeat) left = std::max(0, left - whole);
            const HitDef& h = *m->hit;
            const float sn = std::sin(m->heading), cs = std::cos(m->heading);
            const XMFLOAT3 at = {m->pos.x + h.center.x * cs + h.center.z * sn, m->pos.y + h.center.y,
                                 m->pos.z - h.center.x * sn + h.center.z * cs};
            for (auto& dp : fighters_) {
                Fighter& d = *dp;
                if (d.state != State::Alive || d.appearing || !d.act.Damageable() || d.act.HitState() == "INVINCIBLE")
                    continue;
                const float cy = std::clamp(at.y, d.pos.y, d.pos.y + kHeight);
                const float dist = std::sqrt((at.x - d.pos.x) * (at.x - d.pos.x) + (at.y - cy) * (at.y - cy) +
                                             (at.z - d.pos.z) * (at.z - d.pos.z));
                if (dist > h.radius + kRadius) continue;
                int& left = m->repeat[&d];
                if (left > 0) continue;
                left = 2 * (int(h.interval) & 255);
                GimmickHit(d, h, at, std::max(0.0f, dist - kRadius), m->tag);
            }
            continue;
        }
        if (m->chit.empty()) continue;
        const float dyaw = WrapAngle(m->heading - headingBefore);
        const bool moved = dt == 0 || before.x != m->pos.x || before.y != m->pos.y || before.z != m->pos.z || dyaw != 0;
        if (!moved) continue;
        // Riders: fighters standing on the deck move with it (turned about the boat's centre for small turns; the
        // flip at a harbor, where the next leg runs back, keeps them in place).
        if (dt > 0) {
            for (auto& f : fighters_) {
                float gy;
                if (f->state != State::Alive || !f->onGround) continue;
                if (!m->collision.GroundY(f->pos.x, f->pos.z, f->pos.y + kStepHeight, gy) || std::fabs(gy - f->pos.y) > 30)
                    continue;
                float ox = f->pos.x - before.x, oz = f->pos.z - before.z;
                if (std::fabs(dyaw) < 0.2f) {
                    const float c = std::cos(dyaw), s = std::sin(dyaw);
                    const float rx = ox * c + oz * s, rz = -ox * s + oz * c;  // RotationY(dyaw) on (x, z)
                    ox = rx, oz = rz;
                    f->heading = WrapAngle(f->heading + dyaw);
                }
                f->pos = {m->pos.x + ox, f->pos.y + (m->pos.y - before.y), m->pos.z + oz};
            }
        }
        m->collision.Clear();
        m->collision.AddCcp(m->chit, world);
        m->collision.Build();
    }
}

void Game::GimmickHit(Fighter& d, const HitDef& hit, const XMFLOAT3& at, float dist, const std::string& source) {
    // RECOVERED (66AC0F / 66ACD9 -> 667CE0): kind 47 sends fparam0_ to the shared damage routine as is - no attack /
    // defence levels, guard or difficulty scaling - and HP is clamped at zero. NOT INTEGRATED: the effect slot 9
    // absorption (bit 9 of +2FC, value at +1FC); no rebuilt effect maps to it yet.
    const float damage = hit.fparam0;
    d.hp = std::max(0.0f, d.hp - damage);
    d.flash = damageColorTime_;
    d.sinceDamage = 0;
    d.combo = 0;
    d.attackBuffer = {};
    d.building = false;
    std::printf("hit: %s %s -> %s %.2f damage (gimmick), hp %.1f/%.0f\n", source.c_str(), hit.name.c_str(),
                d.name.c_str(), damage, d.hp, d.stats.hpMax);
    if (d.hp <= 0) {
        d.state = State::Dying;
        d.stateTime = 0;
        d.respawnTimer.Start(RebirthTime(d));
        ++d.deaths;
        StartAction(d, "die");
        d.lastKiller = source;
        std::printf("%s was defeated by %s\n", d.name.c_str(), source.c_str());
        if (d.scriptId >= 0) FireMission("target", d.scriptId), FireMission("standby", d.scriptId);
        return;
    }
    if (d.act.HitState() == "STRONG" || hit.blowRadius <= 0 || dist > hit.blowRadius) return;
    // blowRadius_ / blowRate_ reaction, as for fighters' hits (ApplyHit): blownoff, away from the hit centre.
    float kx = d.pos.x - at.x, kz = d.pos.z - at.z;
    const float kl = std::max(1.0f, std::hypot(kx, kz));
    kx /= kl, kz /= kl;
    StartAction(d, "blownoff");
    d.blown = true;
    d.airTime = 0, d.apex = 0, d.blowFrom = d.pos;
    d.onGround = false;
    d.vel.y = 300 * hit.blowRate + 1600;
    d.knock = {kx * reelSpeed_ * hit.blowRate, 0, kz * reelSpeed_ * hit.blowRate};
    d.faintTimer = 0;
    std::printf("reaction: %s %s\n", d.name.c_str(), d.act.Name().c_str());
}

std::vector<Game::MoverState> Game::Movers() const {
    std::vector<MoverState> out;
    for (const auto& m : movers_)
        out.push_back({m->tag, m->type, stagePaths_[m->legs[m->leg]].name, m->pos, m->heading, m->wait > 0});
    return out;
}

bool Game::DebugPlaceOnMover(size_t i) {
    if (i >= movers_.size()) return false;
    Fighter& p = player();
    p.pos = {movers_[i]->pos.x, movers_[i]->pos.y + 300, movers_[i]->pos.z};
    p.vel = {0, 0, 0};
    p.onGround = false;
    p.fallTop = p.pos.y;
    return true;
}

void Game::RebuildBuildables() {
    buildables_.Clear();
    for (const auto& s : siege_) {
        const Bytes& chit = s.built ? s.chitBuilt : s.chitMaterials;
        if (chit.empty() || (s.built && s.type == "BatteringRam")) continue;
        buildables_.AddCcp(chit, XMLoadFloat4x4(&s.world));
    }
    buildables_.Build();
}

bool Game::InGateOpenBox(const Gate& g, const XMFLOAT3& pos) const {
    const XMMATRIX inv = XMMatrixInverse(nullptr, XMLoadFloat4x4(&g.world));
    XMFLOAT3 l;
    XMStoreFloat3(&l, XMVector3TransformCoord(XMLoadFloat3(&pos), inv));
    return std::fabs(l.x) <= 400 && std::fabs(l.y) <= 300 && std::fabs(l.z + 250) <= 500;
}

std::string Game::PlayerPrompt(std::string& bindingField) const {
    const Fighter& p = player();
    bindingField = "gimmick";
    if (p.state != State::Alive || !matchStarted_ || MatchOver()) return "";
    if (p.riding >= 0) return bindingField = "gimGetOff", "TXHKH00012";  // Get off
    if (PlayerAtShutOwnGate()) return "TXHKH00006";                     // Open castle gate
    for (const auto& m : monuments_)                                     // Hold down to build Tower
        if (!m.castle && m.owner == Team::None && std::hypot(m.pos.x - p.pos.x, m.pos.z - p.pos.z) < kTowerInteractRadius)
            return "TXHKH00001";
    for (const auto& sg : siege_) {
        const float d = std::hypot(sg.pos.x - p.pos.x, sg.pos.z - p.pos.z);
        if (!sg.built && sg.buildPoint > 0 && d < kTowerInteractRadius) {  // materials piles (gimmick key)
            if (sg.type == "Cannon") return "TXHKH00002";
            if (sg.type == "Ballista") return "TXHKH00003";
            if (sg.type == "BatteringRam") return "TXHKH00015";
            if (sg.type == "Ladder") return "TXHKH00005";
        }
        if (sg.built && sg.type != "Ladder" && sg.rider < 0 && d < 300) return bindingField = "gimGetOff", "TXHKH00004";  // Get on
    }
    return "";
}

bool Game::PlayerAtShutOwnGate() const {
    const Fighter& p = player();
    for (const auto& g : gates_)
        if (g->team == p.team && !g->broken && g->phase < 400 && InGateOpenBox(*g, p.pos)) return true;
    return false;
}

void Game::UpdateGates(float dt) {
    // gimmick_castle_gate.json (RECOVERED, docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md): the "open" TrapBox in the
    // gate's frame, centre (0, 0, -250), extents (400, 300, 500) - INFERRED as half-extents, gate rotation applied.
    // Entering it runs the "open" action: trigger off, CastleGateSpeed 4 (= 240/s on phase 0..400, 100 ticks of
    // 1/60 s), speed -4 at TotalFrame 180, trigger back on at 220. The action's frames are counted at 60/s (INFERRED).
    // team_ ENEMY resolves to the owner's opposing team, and that team is EXCLUDED, i.e. the owner's own fighters open
    // it: INFERRED, but the only reading consistent with all 9 shipped trap kinds (battering ram build / ride and
    // sanctuary use ENEMY for the owner's side, sylph traps use ALLY to hit enemies; work/claude/extract_20261110/
    // FINDINGS.md 3b). The gate handler 583D50 itself has no team test (RECOVERED). Phase -> door clip frame is linear
    // (INFERRED: the native phase consumer is not traced). The "blow" LaunchPad box (230..280) is not implemented.
    for (auto& g : gates_) {
        if (g->broken) continue;
        // OBSERVED in Revival (HappyClone 1.70, sseaB 2026-11-15, work/claude/goal/video/gate_open): standing in the
        // box shows "[E] Open castle gate" and the gate stays shut (37 s observed) until the gimmick key is pressed;
        // the native request path (583D90 -> 721AA0) is recovered, its key test is not located. Own-team fighters in
        // the box holding the gimmick key (players: E; bots: their intent) start the action.
        bool inBox = false;
        if (g->armed)
            for (const auto& f : fighters_)
                if (f->team == g->team && f->state == State::Alive && f->gimmickHeld && InGateOpenBox(*g, f->pos))
                    inBox = true;
        if (inBox) {  // start (or restart, once re-armed) the open action
            g->armed = false;
            g->actionTick = 0;
            g->phaseSpeed = 240;
            std::printf("gate: %s open action\n", g->team == Team::White ? "White" : "Black");
        }
        if (g->actionTick >= 0) {
            const float before = g->actionTick;
            g->actionTick += dt * 60;
            if (before < 180 && g->actionTick >= 180) g->phaseSpeed = -240;
            if (before < 220 && g->actionTick >= 220) g->armed = true;
            if (g->actionTick >= 280) g->actionTick = -1;
        }
        const float phaseBefore = g->phase;
        g->phase = std::clamp(g->phase + g->phaseSpeed * dt, 0.0f, 400.0f);
        const char* side = g->team == Team::White ? "White" : "Black";
        if (phaseBefore < 400 && g->phase == 400) std::printf("gate: %s fully open\n", side);
        if (phaseBefore > 0 && g->phase == 0) std::printf("gate: %s closed\n", side);
        const float last = float(std::max(1u, g->clip.frames) - 1);
        const float next = g->phase / 400.0f * last;
        if (next == g->frame && g->collisionBuilt) continue;
        g->frame = next;
        std::vector<float> pos, nrm;
        std::vector<XMFLOAT4X4> joints;
        g->skin->Pose(&g->clip, std::min(g->frame, last - 0.001f), pos, nrm, &joints);
        renderer_->UpdateVertices(g->mesh, pos, nrm);
        const float lift = joints.empty() ? 0.0f : joints[0]._42;  // null1 translation (model space)
        // Move the door collision with the door. The first pass always builds it: before 2026-11-15 a shut door
        // (lift 0 vs the initial -1, a change of exactly 1) never got collision, hidden while gates opened on approach.
        if (!g->collisionBuilt || std::fabs(lift - g->lift) > 1) {
            g->collisionBuilt = true;
            g->lift = lift;
            g->collision.Clear();
            g->collision.AddCcp(g->chit, XMMatrixTranslation(0, lift, 0) * XMLoadFloat4x4(&g->world));
            g->collision.Build();
            float bmn[3], bmx[3];
            g->collision.Bounds(bmn, bmx);
            if (std::getenv("HW_GATE_TRACE"))
                std::printf("gate collision bounds: x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n", bmn[0], bmx[0], bmn[1], bmx[1], bmn[2], bmx[2]);
            if (std::getenv("HW_GATE_TRACE"))
                std::printf("gate collision: %s lift %.1f, %zu triangles\n", side, lift, g->collision.TriangleCount());
        }
    }
}

void Game::StartMatch() {
    matchStarted_ = true;
    for (size_t mesh : barrierMeshes_) renderer_->SetMeshVisible(mesh, false);  // "break" ends invisible
    barriers_.Clear();
    std::printf("play: match started, start barriers removed\n");
    if (bgmId_) {
        char cue[16];
        std::snprintf(cue, sizeof(cue), "BGM%05d", bgmId_);
        PlayCue(cue);
    }
}

void Game::RefreshMonumentVisibility() {
    // buildFieldMonument hides both models: an unbuilt (neutral) tower shows neither.
    for (const auto& m : monuments_) {
        renderer_->SetMeshVisible(m.mesh[0], m.owner == Team::Black);
        renderer_->SetMeshVisible(m.mesh[1], m.owner == Team::White);
    }
}

std::vector<const Game::Monument*> Game::RespawnOptions(Team team) const {
    // Own castle first, then towers the team has built, by tower number.
    std::vector<const Monument*> out;
    for (const auto& m : monuments_)
        if (m.castle && m.owner == team) out.push_back(&m);
    std::vector<const Monument*> towers;
    for (const auto& m : monuments_)
        if (!m.castle && m.owner == team) towers.push_back(&m);
    std::sort(towers.begin(), towers.end(), [](auto* a, auto* b) { return a->number < b->number; });
    out.insert(out.end(), towers.begin(), towers.end());
    return out;
}

bool Game::SpawnPoint(const Monument& m, XMFLOAT3& pos, float& yawDeg, Team team) const {
    if (m.areaShape >= 0) {
        // RECOVERED placement 712BD0 (FINDINGS.md section 13; 21 bounded original-x86 cases): a random point in the
        // monument's area, probed straight down from monumentY + 1000 through the terrain filter 0x3C00 (_Chit /
        // _Chit_fort) to monumentY - 200 (circle) / - 700 (box); accepted below monumentY + 200 / + 700; at most 3
        // tries, after which the last probe start is used. U = (rng & 0x7FFFF) / 524287, S = (rng & 0xFFFFF) / 524287 - 1.
        // Yaw (RECOVERED 712D6F..712D97 with 5C5840): White (team 1) uses param1_, Black (team 0) param2_.
        auto U = [&] { return float(spawnRng_() & 0x7FFFF) / 524287.0f; };
        auto S = [&] { return float(spawnRng_() & 0xFFFFF) / 524287.0f - 1.0f; };
        const bool circle = m.areaShape == 1;
        const float up = 1000, down = circle ? 200.0f : 700.0f;
        XMFLOAT3 at{};
        // Rebuild policy: the native filter 0x3C00 accepts floor, wall, gimmick and building signatures including
        // _Chit_fort, with no roof exclusion (docs/NATIVE_FOLLOWUP_2026-11-15.md section 3), so a probe can stop on
        // a castle wall top natively too and the recovered height check rejects it. Here a too-high hit does not use
        // up one of the 3 recovered tries (up to 12 extra draws) - an explicit deviation. Before 2026-11-15 three such
        // misses dropped the fighter onto the wall (sligB White castle, y 925), out of reach of melee bots below.
        for (int attempt = 0, extra = 0; attempt < 3; ++attempt) {
            float x, z;
            if (circle) {
                const float r = U() * (m.areaR - 100) + 100, th = S() * 3.14159265f;
                x = m.areaX + r * std::sin(th), z = m.areaZ + r * std::cos(th);
            } else {
                const float lx = S() * m.areaHalfX, lz = S() * m.areaHalfZ;
                const float c = std::cos(m.areaAngle), s = std::sin(m.areaAngle);
                x = m.areaX + lx * c + lz * s, z = m.areaZ - lx * s + lz * c;
            }
            at = {x, m.pos.y + up, z};
            float y;
            const bool hit = collision_.GroundY(x, z, m.pos.y + up, y);
            if (hit && y >= m.pos.y - down && y < m.pos.y + up - (up - down)) {
                pos = {x, y, z};
                yawDeg = team == Team::White ? m.dirMin : team == Team::Black ? m.dirMax : 0.5f * (m.dirMin + m.dirMax);
                return true;
            }
            if (hit && y >= m.pos.y + up - (up - down) && extra < 12) ++extra, --attempt;  // a wall top: draw again
        }
        pos = at;  // three misses: the probe start (the fighter then falls)
        yawDeg = team == Team::White ? m.dirMin : team == Team::Black ? m.dirMax : 0.5f * (m.dirMin + m.dirMax);
        return true;
    }
    auto tryAt = [&](float angleDeg, float dist) {
        float x = m.pos.x + std::sin(angleDeg * kDeg) * dist, z = m.pos.z + std::cos(angleDeg * kDeg) * dist, y;
        if (!collision_.GroundY(x, z, m.pos.y + 600, y) || std::fabs(y - m.pos.y) > 600) return false;
        XMFLOAT3 p = collision_.Slide({x, y, z}, kRadius, kStepHeight, kHeight);
        if (std::fabs(p.x - x) + std::fabs(p.z - z) > 1) return false;
        pos = p;
        yawDeg = angleDeg;
        return true;
    };
    if (m.castle) {
        // In front of the castle monument along its facing, as in the tutorial.
        if (tryAt(m.rotY, kCastleSpawnDistance)) return true;
    }
    // Directions within the monument's param1_..param2_ range, centre first.
    const float mid = 0.5f * (m.dirMin + m.dirMax);
    const float dists[] = {m.castle ? kCastleSpawnDistance : kTowerSpawnDistance, kTowerSpawnDistance + 150,
                           kTowerSpawnDistance + 300};
    for (float d : dists)
        for (int k = 0; k <= 8; ++k) {
            float off = (k + 1) / 2 * ((m.dirMax - m.dirMin) / 8.0f) * (k % 2 ? 1 : -1);
            if (tryAt(mid + off, d)) return true;
        }
    XMFLOAT3 p;
    if (collision_.FindSpawn(m.pos.x, m.pos.z, 3000, p)) {
        pos = p;
        yawDeg = mid;
        return true;
    }
    return false;
}

void Game::Spawn(Fighter& f, const Monument& m) {
    float yaw = 0;
    f.lastSpawnTag = m.tag;
    if (!SpawnPoint(m, f.pos, yaw, f.team)) {
        // Special-mode maps (scolA, sdemA, sspcA) place their castles off the map; their spawns are
        // scripted. Until the Squirrel VM runs those scripts, use open ground near the centre.
        if (!collision_.FindSpawn(0, 0, 40000, f.pos)) throw std::runtime_error("no walkable spawn point");
        std::printf("play: %s has no ground nearby (special-mode map); centre fallback spawn\n", m.tag.c_str());
        f.lastSpawnTag += " (fallback)";
    }
    f.heading = yaw * kDeg;
    // scr_PlayerSetForceRespawnPosition: used for one spawn, then cleared (RECOVERED 631C95..631D27: the yaw slot +0x358
    // is reset to its sentinel after use; work/claude/extract_20261110/FINDINGS.md section 12).
    if (&f == &player() && forceRespawn_)
        f.pos = forceRespawnPos_, f.heading = forceRespawnYaw_ * kDeg, forceRespawn_ = false;
    f.home = f.pos;
    if (&f == &player()) PostMission("MESSAGE_PLAYER_SALLY");
    if (&f == &player()) cameraBehindPending_ = true;  // the camera turns behind the player on (re)spawn (INFERRED,
                                                       // as the camReset key does; the native spawn camera is open)
    f.vel = {};
    f.onGround = true;
    f.state = State::Alive;
    f.appearing = true;
    f.stateTime = 0;
    f.hp = f.stats.hpMax;  // ASSUMPTION: full HP on respawn (respawnHpPer_ 25 is not applied; its use is unknown)
    f.combo = 0;
    f.attackBuffer = {};
    f.building = false;
    f.blown = false;
    f.knock = {};
    f.vel = {};
    f.fallTop = -1e9f;  // a fall counts from where the new body starts falling
    f.flash = 0;
    StartAction(f, "appear_respawn");
    SetFighterVisible(f, true);
}

void Game::Die(Fighter& f) {
    if (&f == &player()) firstAppearance_ = false;
    if (&f == &player()) PostMission("MESSAGE_PLAYER_DEAD");
    if (f.state != State::Dying) {  // not a defeat (a fall, ...): TXHML00002 "... died from a suicidal act!"
        f.respawnTimer.Start(RebirthTime(f));
        std::wstring line = strings_.Get("TXHML00002");
        if (const size_t at = line.find(L"[Player1GamerTag]"); at != std::wstring::npos) line.replace(at, 17, LogName(f));
        Log(line);
        f.lastKiller.clear();
    }
    f.state = State::Dead;
    f.building = false;
    if (f.enchantTime > 0) {  // an enchant ends with its holder's death (TXCMA01111)
        f.enchantTime = 0;
        std::printf("enchant: %s %s ended (death)\n", f.name.c_str(), f.enchant.c_str());
    }
    SetFighterVisible(f, false);
    auto opts = RespawnOptions(f.team);
    f.respawnChoice = 0;
    for (size_t i = 0; i < opts.size(); ++i)
        if (opts[i]->tag == f.lastSpawnTag) f.respawnChoice = i;
}

bool Game::DebugPlaceAtTower(int number) {
    for (const auto& m : monuments_) {
        if (m.castle || m.number != number) continue;
        Spawn(player(), m);
        return true;
    }
    return false;
}

bool Game::DebugPlaceOpponent(float distance) {
    if (fighters_.size() < 2) return false;
    Fighter& p = player();
    Fighter& o = *fighters_[1];
    o.pos = {p.pos.x + std::sin(p.heading) * distance, p.pos.y, p.pos.z + std::cos(p.heading) * distance};
    float y;
    if (collision_.GroundY(o.pos.x, o.pos.z, o.pos.y + 200, y)) o.pos.y = y;
    o.heading = std::atan2(p.pos.x - o.pos.x, p.pos.z - o.pos.z);
    if (distance < 0) o.heading = p.heading;  // behind the player, facing the player's back
    o.appearing = false;
    StartAction(o, "stand");
    std::printf("play: opponent %s placed at (%.0f, %.0f, %.0f), %.0f from the player\n", o.name.c_str(), o.pos.x,
                o.pos.y, o.pos.z, std::fabs(distance));
    return true;
}

Game::Monument* Game::NearestTower(const XMFLOAT3& pos, float maxDist) {
    Monument* best = nullptr;
    float bestD = maxDist;
    for (auto& m : monuments_) {
        if (m.castle) continue;
        float d = std::hypot(m.pos.x - pos.x, m.pos.z - pos.z);
        if (d < bestD) best = &m, bestD = d;
    }
    return best;
}

void Game::StartAction(Fighter& f, const std::string& name) {
    const Action* a = f.actions->Find(name);
    static const bool traceActions = std::getenv("HW_TRACE_ACTIONS") != nullptr;  // debug: player action starts
    if (traceActions && &f == &player()) std::printf("action-start %.3f %s\n", runClock_, name.c_str());
    if (!a) {
        std::printf("action %s not found\n", name.c_str());
        return;
    }
    f.act.Start(*f.actions, a, [this](const std::string& n) { return FindClipByName(n); },
                [this, &f](const ActionCommand& c) { OnActionEvent(f, c); });
}

const Clip* Game::FindClipByName(const std::string& name) const {
    auto it = clips_.find(name);
    return it == clips_.end() ? nullptr : &it->second;
}

void Game::Update(float dt, const PlayInput& in, Camera& camera) {
    dt = std::min(dt, 0.05f);
    runClock_ += dt;
    if (MatchOver() && matchEndClock_ < 0) matchEndClock_ = runClock_;
    camera.follow = true;
    camera.fovDeg = stageFovDeg_;  // the stage's StageCameraParam fov_deg
    if (!cameraInitApplied_) {  // the match opens on the data MIDDLE mode unless the caller fixed the pitch (--pitch)
        cameraInitApplied_ = true;
        if (cameraModesLoaded_ && !camera.pitchFromArgs) ApplyCameraMode(camera, 2);
        else cameraBasePitch_ = camera.pitch;
    }
    if (cameraBehindPending_) {  // faceYaw = -camera.yaw: behind the player looks along its heading
        camera.yaw = -player().heading;
        cameraBehindPending_ = false;
    }
    if (!matchStarted_ && !countdownStopped_ && !paused_) {  // ForceStopGameCountDownTimer / PauseOn freeze it
        countdown_ -= dt;
        if (countdown_ <= 0) StartMatch();
    }
    UpdateGates(dt);
    UpdateMovers(dt);
    renderer_->AdvanceUvAnimations(dt);  // stage .rrt texture scrolling (water, waterfalls)
    if (audio_) audio_->Update(dt);
    if (mission_) {
        const size_t errors = mission_->Errors().size();
        mission_->Update(dt);
        for (size_t i = errors; i < mission_->Errors().size(); ++i)  // observable, never silent
            std::fprintf(stderr, "mission script: %s\n", mission_->Errors()[i].c_str());
        for (const auto& line : mission_->Output()) std::printf("script> %s", line.c_str());
        mission_->ClearOutput();
        MissionFrame(dt, camera);
        if (paused_) return;  // scr_PauseOn: the match stands still; the script, dialogs and fades go on
    }
    {  // player controls that only the mission reacts to (MESSAGE_*), and the camera zoom
        const bool camLocked = (inputDisabled_ >> 1) & 1;  // SCR_INPUT_CAMERA (bit 1, script_consts SCR_INPUT_CAMERA)
        if (in.cameraZoom != 0 && !camLocked) {
            const int cur = cameraAngle_ >= 1 ? cameraAngle_ : 2;  // from UP (0) or unset, zoom steps start at MIDDLE
            const int next = std::clamp(cur - in.cameraZoom, 1, 4);
            if (next != cur) {
                cameraAngle_ = next;
                ApplyCameraMode(camera, next);
                PostMission("MESSAGE_CAMERA_CHANGE_ANGLE_TYPE");
            }
        }
        if (in.voiceMacro) {
            voiceWindow_ = !voiceWindow_;
            if (voiceWindow_) PostMission("MESSAGE_OPEN_VOICE_MACRO_WINDOW");
        }
        if (voiceWindow_ && in.vocalize > 0) {  // voice macro ids: up 30000 (greeting, the tutorial's check), others INFERRED
            lastVoice_ = 30000 + (in.vocalize - 1) * 100;
            voiceWindow_ = false;
            PostMission("MESSAGE_PLAYER_VOCALIZE");
        }
        if (in.skillSelectMode != skillSelectMode_) {
            skillSelectMode_ = in.skillSelectMode;
            PostMission(skillSelectMode_ ? "MESSAGE_HUD_ENABLE_SKILL_SELECT" : "MESSAGE_HUD_DISABLE_SKILL_SELECT");
        }
        if (teamChargeLeft_ >= 0 && (teamChargeLeft_ -= dt) < 0) PostMission("MESSAGE_PLAYER_END_TEAM_CHARGE");
    }
    if (matchStarted_ && !MatchOver()) {
        static const bool logClock = std::getenv("HW_LOG_CLOCK") != nullptr;  // debug: match clock once a second
        if (logClock && int(matchTime_) != int(matchTime_ - dt))
            std::printf("clock: %d:%02d\n", int(matchTime_ - dt) / 60, int(matchTime_ - dt) % 60);
        matchTime_ -= dt;
        UpdateLog(dt);
        if (matchTime_ <= 0) {  // ASSUMPTION: at time up the castle with more durability left wins
            PostMission("MESSAGE_GAME_TIME_OVER");
            float hp[3] = {};
            for (const auto& m : monuments_)
                if (m.castle) hp[int(m.owner)] = m.hp;
            if (hp[1] == hp[2]) {
                drawn_ = true;
                std::printf("game set: time up, draw\n");
            } else {
                GameSet(hp[1] > hp[2] ? Team::White : Team::Black, "time up, more castle durability");
            }
        }
    }

    // The player's intent: camera-relative movement.
    Intent pi;
    const float fx = -std::sin(camera.yaw), fz = std::cos(camera.yaw);
    pi.moveX = in.moveZ * fx + in.moveX * fz;
    pi.moveZ = in.moveZ * fz - in.moveX * fx;
    const float len = std::sqrt(pi.moveX * pi.moveX + pi.moveZ * pi.moveZ);
    if (len > 1) pi.moveX /= len, pi.moveZ /= len;
    pi.attack = in.attack;
    pi.specialAttack = in.specialAttack;
    pi.guard = in.guard;
    playerAimYaw_ = -camera.yaw;
    // The default orbit pitch (0.35, camera above looking down) aims level; tilting the view down aims lower.
    playerAimPitch_ = cameraBasePitch_ - camera.pitch;
    if (in.guard && player().actions->Find("fire_ball_start"))  // shooting aims along the camera (INFERRED)
        pi.face = true, pi.faceYaw = -camera.yaw;  // camera forward (-sin yaw, cos yaw) as atan2(x, z)
    pi.gimmick = in.gimmick;
    pi.skill = in.skill;
    pi.skillDown = in.skillDown;
    if (in.selectSkill >= 1 && in.selectSkill <= 9) SelectSkill(player(), (in.selectSkill - 1) / 3, (in.selectSkill - 1) % 3);
    // Siege weapons: the camera's forward (-sin yaw, cos yaw) is heading -yaw in this runtime's convention.
    UpdateSiege(player(), in, -camera.yaw, dt);
    if (player().riding >= 0 && siege_[player().riding].type == "BatteringRam") {  // push the ram
        pi.moveX *= 0.6f;  // PLACEHOLDER pushing speed
        pi.moveZ *= 0.6f;
        pi.attack = false;  // the attack button slams the ram instead
    } else if (player().riding >= 0) {  // mounted: no walking, attacks fire the weapon instead
        pi = Intent{};
        pi.face = true;
        pi.faceYaw = -camera.yaw;
    }
    if (in.debugDie && player().state != State::Dead) Die(player());
    if (in.debugLevelUp && player().level < 5) {  // the normal level-up path (one learning attempt per level)
        Fighter& p = player();
        const float need = levelExp_[p.level + 1] - p.exp;
        const auto it = expEvents_.find("KillEnemyLow");
        if (it != expEvents_.end() && it->second.exp > 0 && need > 0) AddExp(p, "KillEnemyLow", need / it->second.exp + 0.001f);
    }

    for (size_t i = 0; i < fighters_.size(); ++i) {
        Fighter& f = *fighters_[i];
        if (f.robot) {
            if (f.state != State::Alive && f.pilot >= 0) ReleasePilot(f);
            if (f.pilot < 0) continue;  // destroyed robots stay gone
        }
        if (f.state == State::Dead) {
            UpdateDead(f, in, dt, &f == &player() ? &camera : nullptr);
            continue;
        }
        if (f.piloting >= 0) {  // inside the robot: hidden, untargetable (appearing), carried along
            f.appearing = true;
            f.pos = fighters_[f.piloting]->pos;
            continue;
        }
        const bool driven = f.robot || &f == &player();
        Intent intent = MatchOver() ? Intent{} : f.bot ? BotIntent(f, dt) : driven ? pi : Intent{};
        if (f.bot && !MatchOver() && !passiveBots_)  // bots press the gimmick key in their own shut gate's box (rebuild policy)
            for (const auto& g : gates_)
                if (g->team == f.team && !g->broken && g->phase < 400 && InGateOpenBox(*g, f.pos)) intent.gimmick = true;
        if (f.bot && !f.botAttack) {  // mission botDetail_ IsAttack false (e.g. the practice doll)
            intent.attack = false;
            if (f.actions->Find("fire_ball_start")) intent.guard = false;  // a shooter's shot button attacks
        }
        if (f.bot && !f.botSkill) intent.skill = 0;
        UpdateFighter(f, intent, dt);
    }
    for (auto& f : fighters_)
        if (f->state == State::Alive) ResolveHits(*f);
    UpdateProjectiles(dt);
    for (auto& f : fighters_)
        if (f->state != State::Dead && f->piloting < 0 && !(f->robot && f->pilot < 0)) PoseFighter(*f);
    UpdateEnchantGlows();
    UpdateEffects(dt);

    if (player().state != State::Dead) {
        const Fighter& view = player().piloting >= 0 ? *fighters_[player().piloting] : player();
        camera.target[0] = view.pos.x;
        camera.target[1] = view.pos.y + (view.robot ? std::max(300.0f, camera.lookAtHeight) : camera.lookAtHeight);
        camera.target[2] = view.pos.z;
    }
    {  // Camera collision: the layer is RECOVERED (_Dhit, FIL_CAMERA); the pull-in rule is rebuild policy (the native
        // camera update is not traced): pulled in front of the first _Dhit / built surface between target and camera, snapping in
        // and easing back out (2 / s). Without it the 908 cm play camera often sat inside rocks and walls.
        const float fx = std::sin(camera.yaw), fz = -std::cos(camera.yaw);
        const float dist = camera.distance * camera.zoom;
        const XMFLOAT3 from{camera.target[0], camera.target[1], camera.target[2]};
        const XMFLOAT3 to{from.x + std::cos(camera.pitch) * fx * dist, from.y + std::sin(camera.pitch) * dist,
                          from.z + std::cos(camera.pitch) * fz * dist};
        float t = 1, tb = 1;
        // The stage's camera collision _Dhit (native FIL_CAMERA); stages without one fall back to _Chit.
        const CollisionWorld& camWorld = cameraCollision_.TriangleCount() ? cameraCollision_ : collision_;
        if (!camWorld.Raycast(from, to, t)) t = 1;
        if (buildables_.Raycast(from, to, tb)) t = std::min(t, tb);
        const float want = t < 1 ? std::max(0.08f, t - 40.0f / std::max(dist, 1.0f)) : 1.0f;
        camera.pullIn = want < camera.pullIn ? want : std::min(want, camera.pullIn + 2.0f * dt);
        if (std::getenv("HW_TRACE_CAMERA"))
            std::printf("camera: from (%.0f,%.0f,%.0f) to (%.0f,%.0f,%.0f) hit %.3f pull %.3f\n", from.x, from.y, from.z, to.x,
                        to.y, to.z, t, camera.pullIn);
    }
}

void Game::UpdateDead(Fighter& f, const PlayInput& in, float dt, Camera* camera) {
    auto opts = RespawnOptions(f.team);
    if (camera) {  // the player's respawn menu
        if (in.cycleRespawn && !opts.empty()) f.respawnChoice = (f.respawnChoice + 1) % opts.size();
        if (in.selectRespawn >= 0 && size_t(in.selectRespawn) < opts.size()) f.respawnChoice = in.selectRespawn;
    } else {
        f.respawnChoice = 0;  // bots return to their castle
    }
    f.respawnChoice = std::min(f.respawnChoice, opts.empty() ? 0 : opts.size() - 1);
    f.respawnTimer.Update(dt);
    XMFLOAT3 at;
    float yaw;
    if (camera && !opts.empty()) {  // show where the player will appear (the area is sampled at the spawn itself)
        const Monument& sm = *opts[f.respawnChoice];
        at = sm.areaShape >= 0 ? XMFLOAT3{sm.areaX, sm.pos.y, sm.areaZ} : sm.pos;
        camera->target[0] = at.x;
        camera->target[1] = at.y + 70;
        camera->target[2] = at.z;
    }
    const bool held = camera && holdRespawn_ && !sortieQueued_;  // the select screen has not sent the player out yet
    // botDetail_ IsRespawn false (scr_BotPlayerSetRespawnEnable): the bot stays down until the script spawns it.
    if (f.respawnTimer.Seconds() == 0 && !opts.empty() && !held && (!f.bot || (f.respawnEnabled && !f.awaitingSortie))) {
        if (camera) sortieQueued_ = false;
        Spawn(f, *opts[f.respawnChoice]);
        std::printf("%s respawned at %s (%.0f, %.0f, %.0f)\n", f.name.c_str(), f.lastSpawnTag.c_str(), f.pos.x, f.pos.y,
                    f.pos.z);
    }
}

namespace {
bool StartsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
bool IsAttack(const std::string& a) {
    return StartsWith(a, "attack") || StartsWith(a, "guard_attack") || StartsWith(a, "fire_ball") ||
           StartsWith(a, "lightning_bolt") || StartsWith(a, "wind_blast") || StartsWith(a, "ice_shot") ||
           StartsWith(a, "strong_") ||
           (StartsWith(a, "enc_") && a.size() > 7 && a.compare(a.size() - 7, 7, "_attack") == 0);
}
// Mage shot (INFERRED flow; the original selects actions natively). The shot button (RT; KeyboardCustomize
// "shot", which guards for shield classes) runs <family>_start, then one shot per repeat while held, then
// <family>_end (player_mage.json). The family follows the current enchant: Enchant Fire/none -> fire_ball,
// Lightning -> lightning_bolt, Wind -> wind_blast, Ice -> ice_shot. Shot + attack ("RT+A", cam_TUTORIAL_01
// mission01 key help SHOT_03) fires strong_<family>, the max-charge shot. Each shot is the PlayerSkillParam skill
// of that name (FireBall 7 AP ... FireBallS 55 AP); without the AP a fire ball is fire_ball_shot_weak (free).
bool IsShot(const std::string& a) {
    return StartsWith(a, "fire_ball") || StartsWith(a, "lightning_bolt") || StartsWith(a, "wind_blast") ||
           StartsWith(a, "ice_shot") || StartsWith(a, "strong_");
}
std::string ShotFamilyOf(const std::string& enchantKind) {
    if (enchantKind == "SKILL_M_ENCHANT_LIGHTNING") return "lightning_bolt";
    if (enchantKind == "SKILL_M_ENCHANT_WIND") return "wind_blast";
    if (enchantKind == "SKILL_M_ENCHANT_ICE") return "ice_shot";
    return "fire_ball";
}
const char* ShotSkillKind(const std::string& family, bool strong) {
    if (family == "lightning_bolt") return strong ? "SKILL_M_LIGHTNING_BOLT_S" : "SKILL_M_LIGHTNING_BOLT";
    if (family == "wind_blast") return strong ? "SKILL_M_WIND_BLAST_S" : "SKILL_M_WIND_BLAST";
    if (family == "ice_shot") return strong ? "SKILL_M_FROST_SHOT_S" : "SKILL_M_FROST_SHOT";
    return strong ? "SKILL_M_FIRE_BALL_S" : "SKILL_M_FIRE_BALL";
}
bool IsReaction(const std::string& a) {
    return StartsWith(a, "damage_") || StartsWith(a, "reel_") || a == "faint" || a == "guard_damage_back" ||
           a == "blownoff" || a == "super_blownoff" || a == "land" || a == "falldamage";
}
bool IsGuard(const std::string& a) { return a == "guard_on" || a == "guard" || a == "guard_walk" || a == "guard_walk_begin"; }
}  // namespace

void Game::UpdateFighter(Fighter& f, const Intent& in, float dt) {
    f.stateTime += dt;
    f.sinceDamage += dt;
    f.flash = std::max(0.0f, f.flash - dt);
    auto clipLookup = [this](const std::string& n) { return FindClipByName(n); };
    auto events = [this, &f](const ActionCommand& c) { OnActionEvent(f, c); };
    f.act.Update(dt, *f.actions, clipLookup, events);

    if (f.state == State::Dying) {  // the die action plays out, then the respawn menu
        f.respawnTimer.Update(dt);
        if (f.act.Finished() || f.stateTime > 8) Die(f);
        return;
    }
    // HpRecoverSpeed / ApRecoverSpeed per second; after Hp/ApBoostRecoverStartSec without taking damage / using AP
    // the Hp/ApBoostRecoverSpeed rate applies instead (INFERRED trigger: the field names only).
    f.sinceApUse += dt;
    if (f.enchantTime > 0 && (f.enchantTime -= dt) <= 0) std::printf("enchant: %s %s ended\n", f.name.c_str(), f.enchant.c_str());
    f.furyTime = std::max(0.0f, f.furyTime - dt);
    f.superGuardTime = std::max(0.0f, f.superGuardTime - dt);
    if (f.act.Name() == "rush") f.rushTime = std::max(0.0f, f.rushTime - dt);
    if (f.act.Name() == "rocketman_exec") f.rocketTime = std::max(0.0f, f.rocketTime - dt);
    f.spinTime = StartsWith(f.act.Name(), "double_spinning_lv") || StartsWith(f.act.Name(), "charge_attack_pre_lv")
                     ? f.spinTime + dt : 0.0f;
    const bool hpBoost = f.stats.hpBoost > 0 && f.sinceDamage >= f.stats.hpBoostStart;
    const bool apBoost = f.stats.apBoost > 0 && f.sinceApUse >= f.stats.apBoostStart;
    const float hpRate = f.furyTime > 0 ? furyHpRecover_ : hpBoost ? f.stats.hpBoost : f.stats.hpRecover;
    // scr_BotPlayerSetLifeRecover(false): no natural HP recovery (mission02's injured allies wait for a heal).
    if (f.hp < f.stats.hpMax && f.lifeRecover) f.hp = std::min(f.stats.hpMax, f.hp + hpRate * dt);
    if (f.appearing && f.stateTime * 30 >= kAppearDelay + kAppearFrames) f.appearing = false;
    const float apRate = f.furyTime > 0 ? furyApRecover_ : apBoost ? f.stats.apBoost : f.stats.apRecover;
    f.ap = std::min(f.stats.apMax, f.ap + apRate * dt);
    // Recast per skill (63C334..63C3BB: every remaining value decremented and clamped to 0); the slots mirror it.
    for (auto& [skill, left] : f.recast) left = std::max(0.0f, left - dt);
    for (int i = 0; i < 3; ++i) f.cooldown[i] = f.skill[i] ? f.recast[f.skill[i]] : 0.0f;
    // A held skill key (player) keeps a cast loop going and ends it the moment it is released; repeated presses (bots,
    // test drivers) keep it going for 0.6 s after each press (ASSUMPTION, as before).
    if (&f == &player() && f.activeSkill && std::getenv("HW_TRACE_CASTLOOP") && f.act.Name() == f.activeSkill->castLoop)
        std::printf("castloop-input: skill %d down %d held %.2f\n", in.skill, in.skillDown, f.skillHeld);
    if (in.skillDown) f.skillHeld = 0.6f, f.skillKeyDown = true;
    else if (f.skillKeyDown) f.skillHeld = 0, f.skillKeyDown = false;
    else f.skillHeld = in.skill ? 0.6f : std::max(0.0f, f.skillHeld - dt);
    if (f.activeSkill) UpdateSkillChain(f);
    // While a mage shot is held, skill A is the max-shot trigger (RT + A), not the A skill.
    const bool maxShotCombo = in.skill == 1 && in.guard && IsShot(f.act.Name());
    if (in.skill && !maxShotCombo && !f.activeSkill && !f.appearing && !IsReaction(f.act.Name())) UseSkill(f, in.skill - 1);
    else if (in.skill && f.activeSkill && !f.bot && f.skill[in.skill - 1] == f.activeSkill &&
             f.activeSkill->kind.rfind("SKILL_M_ENCHANT_", 0) == 0 && f.act.Name() == f.activeSkill->castLoop)
        f.castRelease = true;  // the second press launches the enchant on the picked ally

    // Action selection: attacks chain through attackN / guard_attackN at AttackWait; reactions, appear and
    // guard transitions run to their end; otherwise guard, build, run or stand from the intent.
    const std::string name = f.act.Name();
    const bool moving = in.moveX * in.moveX + in.moveZ * in.moveZ > 0.01f;
    // Keyboard input is an edge. The stand-in bot AI requests an attack continuously while engaged.
    f.attackBuffer.Update(in.attack && (!f.bot || f.attackBuffer.count == 0), dt);
    Monument* tower = NearestTower(f.pos, kTowerInteractRadius);
    const bool attacking = IsAttack(name) && !f.act.Finished();
    if (name == "faint") f.faintTimer -= dt;  // faint loops (no FrameEnd): it lasts faintTime_
    f.reelTimer = StartsWith(name, "reel_") ? f.reelTimer - dt : 0.0f;
    const bool reacting = f.blown || (IsReaction(name) && (name == "faint"            ? f.faintTimer > 0
                                                         : StartsWith(name, "reel_") ? f.reelTimer > 0
                                                                                     : !f.act.Finished()));
    const bool appearing = name == "appear_respawn" && !f.act.Finished();
    const bool transition = (name == "guard_on" || name == "guard_off") && !f.act.Finished();
    if (f.activeSkill) {
        // a skill chain (UpdateSkillChain) owns the action until it ends
    } else if (IsShot(name)) {
        const std::string& fam = f.shotFamily;
        const bool held = in.guard;  // the shot button, held
        if (held && in.skill == 1 && !StartsWith(name, "strong_") && name != fam + "_end") {
            // RT + A (lesson 2 key help SHOT_03: shot held + skill A): the max-charge shot (if the AP allows).
            FireShot(f, true);
        } else if (f.act.Finished()) {  // start -> shot (repeated while held) -> end
            if (name == fam + "_end") {
            } else if ((name == fam + "_start" || held) && !StartsWith(name, "strong_")) {
                if (!FireShot(f, false)) StartAction(f, fam + "_end");
            } else if (StartsWith(name, "strong_") && held) {
                if (!FireShot(f, false)) StartAction(f, fam + "_end");
            } else {
                StartAction(f, fam + "_end");
            }
        }
    } else if (attacking) {
        if (f.attackBuffer.count > 0 && f.act.ChainReady()) {
            const std::string next = (StartsWith(name, "guard_attack") ? "guard_attack" : "attack") + std::to_string(f.combo + 1);
            const Action* a = f.actions->Find(next);
            bool hasHit = false;  // chains stop where the hit table ends (no H_attack_07/08 for the warrior)
            if (a)
                for (const auto& c : a->commands) hasHit |= c.op == ActionCommand::Op::Hit && combat_.Hit(c.text);
            --f.attackBuffer.count;
            // (The enchanted enc_<element>_attack is the Super Enchant Attack on its own key, not a combo swing:
            // see specialAttack below. Before 2026-11-28 it replaced the sixth swing, INFERRED.)
            if (hasHit) {
                StartAction(f, next);
                ++f.combo;
            } else {
                // End of the chain with the attack still pressed: the six-entry attack table wraps to attack1 (RECOVERED
                // 6A86E0 at 6A88A3..6A8900, docs/NATIVE_FOLLOWUP_2026-11-15.md section 4), started at the last swing's
                // AttackWait (608500 clears the attack-state latch; predicts a 600 ms trail gap, OBSERVED in Revival ~552-585 ms,
                // work/claude/goal/video/attack_chain). Before, the whole attack6 clip played out first (967 ms).
                f.swings = f.combo;
                StartAction(f, StartsWith(name, "guard_attack") ? "guard_attack1" : "attack1");
                f.combo = 1;
            }
        }
    } else if (IsAttack(name) && !IsShot(name) && f.combo) {
        f.swings = f.combo;  // chain over
        f.combo = 0;
    }
    const std::string current = f.act.Name();
    const bool busy = (IsAttack(current) && !f.act.Finished()) || reacting || appearing || transition || f.activeSkill;
    f.gimmickHeld = in.gimmick;
    f.building = !busy && in.gimmick && tower && f.onGround && tower->owner == Team::None;
    f.buildSite = -1;
    if (!f.building && !busy && in.gimmick && f.onGround) {  // else a siege-weapon materials pile in reach
        float bd = kTowerInteractRadius;
        for (size_t i = 0; i < siege_.size(); ++i) {
            const float d = std::hypot(siege_[i].pos.x - f.pos.x, siege_[i].pos.z - f.pos.z);
            if (!siege_[i].built && siege_[i].buildPoint > 0 && d < bd) bd = d, f.buildSite = int(i);
        }
        f.building = f.buildSite >= 0;
    }
    const bool shooter = f.actions->Find("fire_ball_start") != nullptr;  // shot button = shots, not guard
    if (!busy) {
        if (in.specialAttack && f.enchantTime > 0 && (f.cls == "warrior" || f.cls == "cleric") && f.actions->Find(f.enchant)) {
            // PXTIP00020: "Warriors and Clerics can launch the Super Enchant Attack. Press [specialAttack] while your
            // weapon is enchanted. The attack is deadly, but the enchant effect vanishes upon use."
            StartAction(f, f.enchant);
            std::printf("enchant: %s launches the Super Enchant Attack %s (enchant used up)\n", f.name.c_str(), f.enchant.c_str());
            f.enchantTime = 0;
            f.attackBuffer = {};
        } else if (shooter && in.guard && !f.building) {
            f.shotFamily = ShotFamilyOf(f.enchantTime > 0 ? f.enchantKind : "");
            StartAction(f, f.shotFamily + "_start");  // the shot fires after the start animation
            f.attackBuffer = {};
        } else if (f.attackBuffer.count > 0) {
            StartAction(f, in.guard && !shooter ? "guard_attack1" : "attack1");
            f.combo = 1;
            --f.attackBuffer.count;
            f.building = false;
        } else if (f.building) {
            if (current != "manufacture_monument" || f.act.Finished()) StartAction(f, "manufacture_monument");
        } else if (in.guard && !shooter) {
            const char* want = moving ? "guard_walk" : "guard";
            if (!IsGuard(current)) StartAction(f, "guard_on");
            else if (current != want && (current != "guard_on" || f.act.Finished())) StartAction(f, want);
        } else if (IsGuard(current)) {
            StartAction(f, "guard_off");
        } else {
            const char* want = moving ? "run" : "stand";
            if (current != want) StartAction(f, want);
        }
    }

    // Movement: PlayerBasicParam rates while attacking (attackSpeedRate_) and guarding (guardSpeedRate_);
    // none while reacting, appearing, building or raising the guard.
    const std::string now = f.act.Name();
    float rate = 1;
    if (IsAttack(now) || f.activeSkill) rate = attackSpeedRate_;  // ASSUMPTION: skills move like attacks
    if (now == "charge_attack_begin" || StartsWith(now, "charge_attack_pre_lv")) rate = chargeAttackSpeedRate_;
    if (f.act.HitState() == "GUARD" || IsGuard(now)) rate = guardSpeedRate_;
    if (IsReaction(now) || f.appearing || f.building || now == "guard_on" || now == "guard_off") rate = 0;
    // damage_<dir> reactions keep partial control: (back)DamageSpeedRate_ / (back)DamageRotRate_ (INFERRED from the
    // PlayerBasicParam names; other reactions stop movement).
    float rotRate = 1;
    if (StartsWith(now, "damage_") && !f.blown) {
        const bool fromBack = now == "damage_back";
        rate = fromBack ? backDamageSpeedRate_ : damageSpeedRate_;
        rotRate = fromBack ? backDamageRotRate_ : damageRotRate_;
    }
    const float speed = f.stats.moveSpeed * kMoveSpeedToWorld * rate;
    f.vel.x = in.moveX * speed;
    f.vel.z = in.moveZ * speed;
    if (StartsWith(now, "double_spinning_lv")) {  // steerable spin at doubleSpinningSpeed_
        f.vel.x = in.moveX * doubleSpinningSpeed_;
        f.vel.z = in.moveZ * doubleSpinningSpeed_;
    }
    if (!f.bot && f.activeSkill && f.activeSkill->kind.rfind("SKILL_M_ENCHANT_", 0) == 0 && now == f.activeSkill->castLoop) {
        // Ally selection (PXMPG40007 "Select an ally with directional input"): the stick picks the living ally within
        // enchant*SelectionRadius_ 3000 whose direction from the caster is closest to it (within 60 degrees); the pick
        // stays when the stick is released; the caster itself is the default. Direction matching and the 60-degree
        // window are ESTIMATES (the native selector is not traced).
        if (moving) {
            const float sl = std::hypot(in.moveX, in.moveZ);
            float best = std::cos(60 * kDeg);
            for (size_t i = 0; i < fighters_.size(); ++i) {
                const Fighter& o = *fighters_[i];
                if (&o == &f || o.team != f.team || o.state != State::Alive || o.robot || o.piloting >= 0) continue;
                const float dx = o.pos.x - f.pos.x, dz = o.pos.z - f.pos.z, d = std::hypot(dx, dz);
                if (d < 1 || d > enchantSelectionRadius_) continue;
                const float c = (dx * in.moveX + dz * in.moveZ) / (d * sl);
                if (c > best) best = c, f.enchantPick = int(i);
            }
        }
        if (f.enchantPick >= 0 && size_t(f.enchantPick) < fighters_.size() && fighters_[f.enchantPick].get() != &f) {
            const Fighter& o = *fighters_[f.enchantPick];
            f.heading = std::atan2(o.pos.x - f.pos.x, o.pos.z - f.pos.z);  // the caster turns to its pick
        }
        f.vel.x = f.vel.z = 0;
    }
    if (f.aiming && f.activeSkill && now == f.activeSkill->castLoop) {
        // The stick moves the spell cursor instead of the caster. Speed and reach are the PlayerBasicParam literals named
        // after the skill: lightStrikeCursorSpeed_ 750 / lightStrikeCursorDistLimit_ 2800 for Lightning Strike,
        // captureCursorSpeed_ 750 / captureCursorDistLimit_ 1850 otherwise (mapping by name INFERRED; the native
        // cursor update is not traced; iceShotCursor* belongs to the ice-enchanted shot, not a cast).
        const bool strike = f.activeSkill->kind == "SKILL_M_LIGHTNING_STRIKE";
        const float cursorSpeed = strike ? lightStrikeCursorSpeed_ : captureCursorSpeed_;
        const float cursorLimit = strike ? lightStrikeCursorDistLimit_ : captureCursorDistLimit_;
        if (strike && !f.bot) {
            // Lightning Strike, as in Revival and the tutorial text (PXCMA01202 "Hold down the skill icon to aim, then
            // release! You can use right and left keys, too!"): while the key is held the marker starts at the caster
            // and moves out along the caster's facing at lightStrikeCursorSpeed_ 750/s, following the ground; left /
            // right turn it. Releasing casts at the marker; at lightStrikeCursorDistLimit_ 2800 it casts by itself.
            // OBSERVED behaviour (user description) with the data's speed / limit; the native cursor update is not
            // traced: start distance 0, turn rate kLightStrikeTurn and the 300-unit ground step are ESTIMATES.
            constexpr float kLightStrikeTurn = 120;  // deg/s at full left / right (ESTIMATE)
            if (!f.cursorMoved) f.cursorMoved = true, f.aimYaw = f.heading, f.cursorDist = 0, f.cursor = f.pos;
            const float rx = std::cos(f.aimYaw), rz = -std::sin(f.aimYaw);  // the aim direction's right
            f.aimYaw = WrapAngle(f.aimYaw + (in.moveX * rx + in.moveZ * rz) * kLightStrikeTurn * kDeg * dt);
            f.cursorDist = std::min(cursorLimit, f.cursorDist + cursorSpeed * dt);
            const float x = f.pos.x + std::sin(f.aimYaw) * f.cursorDist, z = f.pos.z + std::cos(f.aimYaw) * f.cursorDist;
            float gy = 0, by = 0;
            const float top = f.cursor.y + 300;  // climbs up to 300 per step, drops to any lower ground
            bool ground = collision_.GroundY(x, z, top, gy);
            if (buildables_.GroundY(x, z, top, by) && (!ground || by > gy)) gy = by, ground = true;
            f.cursor = {x, ground ? gy : f.cursor.y, z};
            f.heading = f.aimYaw;  // the caster faces its marker
            if (f.cursorDist >= cursorLimit && !f.castRelease) {
                f.castRelease = true;
                std::printf("spell cursor: %s reached %.0f, casting\n", f.name.c_str(), cursorLimit);
            }
            f.vel.x = f.vel.z = 0;
        } else if (!f.cursorMoved) {
            f.cursor = AutoSpellTarget(f);
        }
        if (moving && !(strike && !f.bot)) {
            f.cursorMoved = true;
            f.cursor.x += in.moveX * cursorSpeed * dt;
            f.cursor.z += in.moveZ * cursorSpeed * dt;
            const float dx = f.cursor.x - f.pos.x, dz = f.cursor.z - f.pos.z, d = std::hypot(dx, dz);
            if (d > cursorLimit)
                f.cursor.x = f.pos.x + dx / d * cursorLimit, f.cursor.z = f.pos.z + dz / d * cursorLimit;
        }
        f.vel.x = f.vel.z = 0;
    }
    const bool rocket = now == "rocketman_exec" || now == "rocketman_end";
    if (rocket) {
        f.vel.x = std::sin(f.heading) * rocketmanSpeed_;
        f.vel.z = std::cos(f.heading) * rocketmanSpeed_;
    }
    const bool rushing = now == "rush" && f.rushTime > 0;
    if (rushing) {  // straight ahead at rushSpeed_; the stick steers at rushTurnSpeed_
        f.vel.x = std::sin(f.heading) * rushSpeed_;
        f.vel.z = std::cos(f.heading) * rushSpeed_;
    }
    if (f.blown) {  // blownoff flight: no steering (see ApplyHit)
        f.vel.x = f.knock.x;
        f.vel.z = f.knock.z;
        f.airTime += dt;
        f.apex = std::max(f.apex, f.pos.y - f.blowFrom.y);
    } else if (StartsWith(now, "reel_") && f.reelTimer > 0) {  // stumble push (see ApplyHit)
        f.vel.x += f.knock.x;
        f.vel.z += f.knock.z;
    } else {
        f.knock = {};
    }
    float targetHeading = f.heading;
    if (f.building && f.buildSite >= 0)
        targetHeading = std::atan2(siege_[f.buildSite].pos.x - f.pos.x, siege_[f.buildSite].pos.z - f.pos.z);
    else if (f.building && tower) targetHeading = std::atan2(tower->pos.x - f.pos.x, tower->pos.z - f.pos.z);
    else if (in.face) targetHeading = in.faceYaw;
    else if (moving && (rate > 0 || rushing || rocket) && f.act.HitState() != "GUARD")
        targetHeading = std::atan2(in.moveX, in.moveZ);
    float diff = WrapAngle(targetHeading - f.heading);
    float step = (rocket ? rocketmanTurnSpeed_ : rushing ? rushTurnSpeed_ : IsAttack(now) ? attackTurnSpeed_ : turnSpeed_) *
                 rotRate * kDeg * dt;
    f.heading = WrapAngle(f.heading + std::clamp(diff, -step, step));
    f.vel.y -= (rocket ? kGravity / rocketmanAntigravity_ : kGravity) * dt;
    if (f.blown && f.vel.y >= 0) f.vel.y += 0.5f * kGravity * dt;  // 0x6B3190: half gravity while rising
    f.vel.y = std::max(f.vel.y, -kTerminalFall);

    XMFLOAT3 next = {f.pos.x + f.vel.x * dt, f.pos.y + f.vel.y * dt, f.pos.z + f.vel.z * dt};
    if (rocket && next.y > f.rocketBase + rocketmanHeight_) {  // flight ceiling
        next.y = f.rocketBase + rocketmanHeight_;
        f.vel.y = std::min(f.vel.y, 0.0f);
    }
    const XMFLOAT3 want = next;
    next = SweepMove(f.pos, next);
    if (&f == &player() && std::getenv("HW_TRACE_SLIDE") && std::hypot(want.x - next.x, want.z - next.z) > 20)
        std::printf("slide: at (%.0f,%.0f,%.0f) wanted (%.0f,%.0f) got (%.0f,%.0f)\n", f.pos.x, f.pos.y, f.pos.z, want.x,
                    want.z, next.x, next.z);
    // On the ground the probe also reaches up the steepest walkable slope (collision kWalkable |n.y| 0.6 -> rise
    // 0.8/0.6 per unit) over the distance moved, so ramps such as built ladders (~44 deg) are climbed at run speed.
    // Airborne, the probe starts from the frame's start height: a fast fall crossing a floor within one frame
    // otherwise tunnels through it (sligB castle courtyard, stage floor y ~150, entered from the wall at y 700).
    float probe = std::max(next.y, f.pos.y) + kStepHeight;
    if (f.onGround) probe = f.pos.y + kStepHeight + std::hypot(next.x - f.pos.x, next.z - f.pos.z) * (0.8f / 0.6f);
    float ground, onBuilt;
    bool hasGround = collision_.GroundY(next.x, next.z, probe, ground);
    if (buildables_.GroundY(next.x, next.z, probe, onBuilt) && (!hasGround || onBuilt > ground))
        ground = onBuilt, hasGround = true;  // ladders, piles
    for (const auto& m : movers_)  // raft decks
        if (!m->chit.empty() && m->collision.GroundY(next.x, next.z, probe, onBuilt) && (!hasGround || onBuilt > ground))
            ground = onBuilt, hasGround = true;
    // Holes in the stage collision (some rock patches on sligB have no _Chit floor): where the walkable navmesh has a
    // floor near the fighter, stand on it instead of dropping through the map. OURS (a rebuild workaround).
    // A fall can cross that floor within one frame (e.g. dropping from the sligB castle wall into its courtyard,
    // which has no _Chit floor): accept a navmesh floor between the start and the end height of this frame too.
    if (!hasGround) {
        float navY;
        const float navProbe = std::max(probe, f.pos.y + kStepHeight);
        if (nav_.HeightAt(next.x, next.z, f.pos.y, navY) && navY <= navProbe && navY > std::min(f.pos.y, next.y) - 400)
            ground = navY, hasGround = true;
    }
    // Drops up to fallDistance_ are walked down; larger ones become a fall.
    if (hasGround && f.vel.y <= 0 && next.y <= ground + (f.onGround ? fallDistance_ : 0.0f)) {
        const float drop = f.onGround ? 0.0f : f.fallTop - ground;
        next.y = ground;
        f.vel.y = 0;
        f.onGround = true;
        // Fall damage (PlayerBasicParam): fallDamageHp_ at fallDamageDistance_, rising to fallDamageHpMax_ at
        // fallDamageDistanceMax_ (INFERRED: linear between them), with the falldamage action.
        bool hurt = false;
        if (drop >= fallDamageDistance_ && f.state == State::Alive && !f.appearing) {
            const float t = std::clamp((drop - fallDamageDistance_) /
                                           std::max(1.0f, fallDamageDistanceMax_ - fallDamageDistance_), 0.0f, 1.0f);
            const float damage = fallDamageHp_ + (fallDamageHpMax_ - fallDamageHp_) * t;
            f.hp = std::max(0.0f, f.hp - damage);
            f.sinceDamage = 0;
            std::printf("fall damage: %s fell %.0f, %.1f damage, hp %.1f/%.0f\n", f.name.c_str(), drop, damage, f.hp,
                        f.stats.hpMax);
            if (f.hp <= 0) {
                f.state = State::Dying;
                f.stateTime = 0;
                f.respawnTimer.Start(RebirthTime(f));
                ++f.deaths;
                StartAction(f, "die");
            } else {
                StartAction(f, "falldamage");
            }
            hurt = true;
        }
        if (f.blown) {  // native state after blownoff: "land" (0x6B3260)
            f.blown = false;
            f.knock = {};
            if (f.state == State::Alive && !hurt) StartAction(f, "land");
            std::printf("%s landed: %.2fs in the air, rose %.0f, carried %.0f units\n", f.name.c_str(), f.airTime,
                        f.apex, std::hypot(next.x - f.blowFrom.x, next.z - f.blowFrom.z));
        }
    } else {
        if (f.onGround) f.fallTop = f.pos.y;
        f.onGround = false;
        f.fallTop = std::max(f.fallTop, next.y);
    }
    if (&f == &player() && std::getenv("HW_TRACE_SLIDE") && std::hypot(next.x - f.pos.x, next.z - f.pos.z) > 40)
        std::printf("move: %.0f in a tick, vel (%.0f,%.0f,%.0f) action %s blown %d knock (%.0f,%.0f)\n",
                    std::hypot(next.x - f.pos.x, next.z - f.pos.z), f.vel.x, f.vel.y, f.vel.z, f.act.Name().c_str(),
                    int(f.blown), f.knock.x, f.knock.z);
    if (static const bool trace = std::getenv("HW_TRACE_COLLISION") != nullptr; trace && f.state == State::Alive) {
        // Collision audit: the frame's move crossed a stage / built wall at knee, waist or head height, or passed down
        // through a stage floor that was under it (the controller resolves end positions only).
        float t = 0;
        for (const float h : {kStepHeight + 10, 60.0f, kHeight - 10})
            if (collision_.RaycastWalls({f.pos.x, f.pos.y + h, f.pos.z}, {next.x, next.y + h, next.z}, t) ||
                buildables_.RaycastWalls({f.pos.x, f.pos.y + h, f.pos.z}, {next.x, next.y + h, next.z}, t)) {
                std::printf("collision-cross: %s wall at h %.0f, (%.0f, %.0f, %.0f) -> (%.0f, %.0f, %.0f) action %s\n",
                            f.name.c_str(), h, f.pos.x, f.pos.y, f.pos.z, next.x, next.y, next.z, f.act.Name().c_str());
                break;
            }
        float gy = 0;
        if (next.y < f.pos.y - 1 && collision_.GroundY(next.x, next.z, f.pos.y + 1, gy) && gy > next.y + 30 &&
            gy <= f.pos.y + 1)
            std::printf("collision-floor: %s through the floor at y %.0f, (%.0f, %.0f, %.0f) -> y %.0f\n", f.name.c_str(), gy,
                        f.pos.x, f.pos.y, f.pos.z, next.y);
    }
    f.pos = next;

    if (const std::string& act = f.act.Name(); act == "repair_loop" || act == "repair_walk") {
        // Engineer Repair: repairSpeed_ 400 durability per second to the nearest damaged own castle, tower or gate
        // in reach (INFERRED use of the PlayerBasicParam value; reach = interact radius + the gimmick's radius).
        float* hp = nullptr;
        float hpMax = 0, best = 1e9f;
        std::string what;
        for (auto& m : monuments_) {
            const float d = std::hypot(m.pos.x - f.pos.x, m.pos.z - f.pos.z) - m.radius;
            if (m.owner == f.team && m.hp > 0 && m.hp < m.buildPoint && d < kTowerInteractRadius && d < best)
                best = d, hp = &m.hp, hpMax = m.buildPoint, what = m.castle ? "castle" : "tower";
        }
        for (auto& g : gates_) {
            const float d = std::hypot(g->pos.x - f.pos.x, g->pos.z - f.pos.z) - g->radius;
            if (g->team == f.team && !g->broken && g->hp < g->hpMax && d < kTowerInteractRadius && d < best)
                best = d, hp = &g->hp, hpMax = g->hpMax, what = "gate";
        }
        if (hp) {
            const bool first = f.repairLog <= 0;
            *hp = std::min(hpMax, *hp + repairSpeed_ * dt);
            f.repairLog -= dt;
            if (first) {
                f.repairLog = 1;
                std::printf("repair: %s repairs own %s, %.0f/%.0f\n", f.name.c_str(), what.c_str(), *hp, hpMax);
            }
        }
    }
    if (f.building && f.buildSite >= 0) {
        // Siege weapon from its materials pile: ConstructSpeed per second against prototypes_ buildPoint_
        // (same INFERRED rate as towers; buildTime_ is 1 for these prototypes).
        Siege& sg = siege_[f.buildSite];
        sg.progress += f.stats.constructSpeed * dt;
        if (sg.progress >= sg.buildPoint) {
            sg.built = true;
            sg.hp = sg.hpMax;
            sg.team = f.team;  // whoever builds it owns it
            if (sg.meshMaterials != SIZE_MAX) renderer_->SetMeshVisible(sg.meshMaterials, false);
            if (sg.meshBuilt != SIZE_MAX) renderer_->SetMeshVisible(sg.meshBuilt, true);
            f.building = false;
            std::printf("built %s %s by %s (%.0f points)\n", sg.type.c_str(), sg.tag.c_str(), f.name.c_str(), sg.buildPoint);
            RebuildBuildables();
            AddExp(f, "Build" + sg.type);  // BuildCannon / BuildBallista / BuildBatteringRam / BuildLadder
        }
    } else if (f.building && tower) {
        tower->progress += f.stats.constructSpeed * tower->buildTime * dt;
        if (tower->progress >= tower->buildPoint) {
            tower->owner = f.team;
            Log(LogTemplate("TXHML00005", tower->number));  // "Tower %d has been built!"
            FireMission("buildmonu", 0, tower->tag);
            tower->hp = tower->buildPoint;
            tower->progress = 0;
            f.building = false;
            RefreshMonumentVisibility();
            std::printf("tower %d is now %s\n", tower->number, TeamName(tower->owner));
            AddExp(f, "BuildMonument");
        }
    }
    if (f.pos.y < fallDieY_) {
        {
            float cy = -1e9f, by = -1e9f, ny = -1e9f;
            const bool hc = collision_.GroundY(f.pos.x, f.pos.z, 5000, cy), hb = buildables_.GroundY(f.pos.x, f.pos.z, 5000, by);
            const bool hn = nav_.HeightAt(f.pos.x, f.pos.z, 5000, ny);
            std::printf("fell out: %s at (%.0f, %.0f, %.0f); floors from y 5000: stage %s%.0f buildables %s%.0f navmesh %s%.0f\n",
                        f.name.c_str(), f.pos.x, f.pos.y, f.pos.z, hc ? "" : "none ", hc ? cy : 0.0f, hb ? "" : "none ",
                        hb ? by : 0.0f, hn ? "" : "none ", hn ? ny : 0.0f);
        }
        Die(f);
    }
}

Game::Intent Game::BotIntent(Fighter& f, float dt) {
    if (f.scriptHold) return {};  // the mission script holds this bot (Stay / ActionTrigger(false))
    if (f.defendTrap >= 0) {  // defend a mission trap's area: fight enemies near it, else go back to its centre
        const Trap* area = nullptr;
        for (const Trap& t : traps_)
            if (t.id == f.defendTrap) area = &t;
        if (area) {
            const float reach = (area->sphere ? area->r : std::max(area->sx, area->sz) / 2) + 600;
            bool threat = false;
            for (const auto& e : fighters_)
                threat = threat || (e->team != f.team && e->state == State::Alive &&
                                    std::hypot(e->pos.x - area->c.x, e->pos.z - area->c.z) < reach);
            if (!threat) {
                Intent in;
                const float dx = area->c.x - f.pos.x, dz = area->c.z - f.pos.z, d = std::hypot(dx, dz);
                if (d > 150) in.moveX = dx / d, in.moveZ = dz / d;
                return in;
            }
        }
    } else if (f.tracking && f.team == player().team && player().state == State::Alive) {
        // BEHAVIOR_TRACKING (INFERRED): fight enemies within 1500 of the player, else follow it to within 400.
        const Fighter& p = player();
        bool threat = false;
        for (const auto& e : fighters_)
            threat = threat || (e->team != f.team && e->state == State::Alive &&
                                std::hypot(e->pos.x - p.pos.x, e->pos.z - p.pos.z) < 1500);
        if (!threat) {
            Intent in;
            const float dx = p.pos.x - f.pos.x, dz = p.pos.z - f.pos.z, d = std::hypot(dx, dz);
            if (d > 400) in.moveX = dx / d, in.moveZ = dz / d;
            return in;
        }
    } else if (f.defendHome) {  // BEHAVIOR_DEFENSE (INFERRED): fight enemies within BehaviorParamF of home, else go home
        bool threat = false;
        for (const auto& e : fighters_)
            threat = threat || (e->team != f.team && e->state == State::Alive &&
                                std::hypot(e->pos.x - f.home.x, e->pos.z - f.home.z) < f.defendRadius);
        if (!threat) {
            Intent in;
            const float dx = f.home.x - f.pos.x, dz = f.home.z - f.pos.z, d = std::hypot(dx, dz);
            if (d > 150) in.moveX = dx / d, in.moveZ = dz / d;
            return in;
        }
    }
    // PLACEHOLDER behaviour (the original bot logic is native code; BotSetting.json holds only names, looks and
    // equipment). Goals in order: the nearest enemy fighter in sight; else, if the mission lets the team march
    // (scr_BotPlayerSetMarchCastleMonument), the enemy gate until it breaks, then the enemy castle monument.
    // Movement follows navmesh A* waypoints with stuck detection. All distances are runtime estimates.
    constexpr float kSight = 2500, kEngage = 150, kGuardTime = 1.2f;  // ESTIMATES (melee swing reach ~200)
    Intent it;
    if (passiveBots_ || !matchStarted_) return it;
    const Fighter* target = nullptr;
    float best = kSight;
    for (const auto& o : fighters_) {
        if (o->team == f.team || o->state != State::Alive) continue;  // appearing (invincible) enemies still draw bots
        // Rebuild policy: melee bots skip enemies far above or below (on a wall top), which they cannot reach; else
        // both sides stand guarding at the wall foot (seen at 60 action frames/s, sligB, 2026-11-15).
        if (!f.actions->Find("fire_ball_start") && std::fabs(o->pos.y - f.pos.y) > 300) continue;
        const float d = std::hypot(o->pos.x - f.pos.x, o->pos.z - f.pos.z);
        if (d < best) best = d, target = o.get();
    }
    XMFLOAT3 goal = {};
    // Ranged classes keep their distance (ESTIMATE 1500: about half of fire_ball rangeDistance_ 3000).
    const bool ranged = f.actions->Find("fire_ball_start") != nullptr;
    float reach = ranged ? 1500 : kEngage;
    if (target) {
        goal = target->pos;
        f.goalName = target->name;
    } else {
        const bool march = botMarchCastle_[f.team == Team::White ? 1 : 0];
        const Gate* gate = nullptr;
        for (const auto& g : gates_)
            if (g->team != f.team && !g->broken) gate = g.get();
        const Monument* castle = nullptr;
        for (const auto& m : monuments_)
            if (m.castle && m.owner != f.team && m.owner != Team::None && m.hp > 0) castle = &m;
        // Towers first (PLACEHOLDER priority): the nearest neutral tower within 5000 to build (hold the gimmick
        // key), else the nearest enemy tower within 3000 to break.
        const Monument* tower = nullptr;
        bool buildTower = false;
        float tb = 5000;
        for (const auto& m : monuments_)
            if (!m.castle && m.owner == Team::None) {
                const float d = std::hypot(m.pos.x - f.pos.x, m.pos.z - f.pos.z);
                // Hysteresis (rebuild policy): a bot already heading to this tower keeps it within 6000, so a graph
                // route that bends around terrain does not flip the objective at the 5000 boundary.
                const bool committed = f.goalName == "build tower " + std::to_string(m.number);
                if (d < (committed ? std::max(tb, 6000.0f) : tb)) tb = d, tower = &m, buildTower = true;
            }
        if (!tower) {
            tb = 3000;
            for (const auto& m : monuments_)
                if (!m.castle && m.owner != Team::None && m.owner != f.team && m.hp > 0) {
                    const float d = std::hypot(m.pos.x - f.pos.x, m.pos.z - f.pos.z);
                    if (d < tb) tb = d, tower = &m;
                }
        }
        if (tower) {
            goal = tower->pos;
            reach = buildTower ? kTowerInteractRadius - 80 : tower->radius + 120;
            f.goalName = (buildTower ? "build tower " : "attack tower ") + std::to_string(tower->number);
            const float d = std::hypot(goal.x - f.pos.x, goal.z - f.pos.z);
            if (buildTower && d <= reach) {
                it.gimmick = true;
                it.face = true;
                it.faceYaw = std::atan2(goal.x - f.pos.x, goal.z - f.pos.z);
                return it;
            }
        } else if (!march || (!gate && !castle)) {
            f.goalName = "hold";
            return it;
        }
        if (tower) {
        } else if (gate) {
            goal = gate->pos;
            reach = gate->radius + 120;
            f.goalName = "gate";
        } else {
            goal = castle->pos;
            reach = castle->radius + 120;
            f.goalName = "castle " + castle->tag;
        }
    }
    const float dx = goal.x - f.pos.x, dz = goal.z - f.pos.z, d = std::hypot(dx, dz);
    if (d > reach) {
        f.thinkTimer -= dt;
        f.stuckTimer += dt;
        if (f.stuckTimer > 1.5f) {  // stuck: less than 40 units in 1.5 s -> re-path and sidestep briefly
            if (std::hypot(f.pos.x - f.progressPos.x, f.pos.z - f.progressPos.z) < 40) {
                // Rebuild policy (2026-11-15): sidesteps alternate sides and grow with each failure, and after six
                // stuck re-paths the bot returns to the graph route; before, one fixed side and a navmesh path that
                // led back into the same obstacle left bots running in place (sligB castle corners, raised docks).
                f.thinkTimer = 0;
                ++f.stuckRepaths;
                f.sidestep = 0.6f + 0.3f * std::min(f.stuckRepaths, 5);
                if (f.stuckRepaths >= 6) f.stuckRepaths = 0;
            }
            f.progressPos = f.pos;
            f.stuckTimer = 0;
        }
        if (f.thinkTimer <= 0 || std::hypot(goal.x - f.pathGoal.x, goal.z - f.pathGoal.z) > 300) {
            const bool newGoal = std::hypot(goal.x - f.pathGoal.x, goal.z - f.pathGoal.z) > 300;
            if (newGoal) f.stuckRepaths = 0;
            // Objective route over the stage route graph (RECOVERED rules: XZ A*, one-way edges, team tags), with the
            // navmesh for local movement: after two stuck re-paths on one goal, or when the graph has no route, the
            // bot follows a navmesh path instead (rebuild policy; the native local avoidance is not traced).
            std::vector<XMFLOAT3> route;
            std::vector<int> ids;
            if (!graph_.Empty() && f.stuckRepaths < 2) route = GraphRoute(f.pos, goal, f.team, &ids);
            if (!route.empty()) {
                route.push_back(goal);
                // Local movement on the navmesh between graph waypoints far apart: long "kind 1" edges (e.g. sligB
                // 137-210, 6600 units) are not straight walkable lines, and straight steering ran bots into the ridge
                // between them (rebuild policy, 2026-11-15).
                std::vector<XMFLOAT3> local;
                XMFLOAT3 from = f.pos;
                for (const XMFLOAT3& w : route) {
                    if (std::hypot(w.x - from.x, w.z - from.z) > 1200) {
                        std::vector<XMFLOAT3> leg = nav_.Path(from, w);
                        if (leg.size() > 1) local.insert(local.end(), leg.begin(), leg.end() - 1);
                    }
                    local.push_back(w);
                    from = w;
                }
                route = std::move(local);
                f.path = std::move(route), f.graphRoute = true;
            } else {
                f.path = nav_.Path(f.pos, goal), f.graphRoute = false;
            }
            if (newGoal && !target) {  // objectives only (chasing a fighter re-paths constantly)
                std::string list;
                for (int id : ids) list += (list.empty() ? "" : ",") + std::to_string(id);
                std::printf("bot route: %s (%s) to %s: %s, %zu waypoints [%s]\n", f.name.c_str(), TeamName(f.team),
                            f.goalName.c_str(), f.graphRoute ? "graph" : "navmesh", f.path.size(), list.c_str());
            }
            f.pathIndex = 0;
            f.pathGoal = goal;
            f.thinkTimer = 2;
        }
        while (f.pathIndex < f.path.size() &&
               std::hypot(f.path[f.pathIndex].x - f.pos.x, f.path[f.pathIndex].z - f.pos.z) < 80)
            ++f.pathIndex;
        // Close to a fighter: steer straight at it (waypoints could lead around and behind the target).
        XMFLOAT3 step = (target && d < 600) || f.pathIndex >= f.path.size() ? goal : f.path[f.pathIndex];
        float gx = step.x - f.pos.x, gz = step.z - f.pos.z;
        if (f.sidestep > 0) {  // perpendicular nudge around corners, alternating sides per stuck re-path
            f.sidestep -= dt;
            std::swap(gx, gz);
            if (f.stuckRepaths % 2) gz = -gz; else gx = -gx;
        }
        float gl = std::hypot(gx, gz);
        if (gl > 1) gx /= gl, gz /= gl;
        // Separation steering from nearby team-mates (ESTIMATE: 120 units), so groups do not merge into one spot.
        for (const auto& o : fighters_) {
            if (o.get() == &f || o->team != f.team || o->state != State::Alive) continue;
            const float ox = f.pos.x - o->pos.x, oz = f.pos.z - o->pos.z, od = std::hypot(ox, oz);
            if (od >= 120) continue;
            if (od < 1) {  // exactly overlapping: split by fighter order
                const float side = (&f < o.get()) ? 1.0f : -1.0f;
                gx += -gz * side;
                gz += gx * side;
            } else {
                gx += ox / od * (120 - od) / 120;
                gz += oz / od * (120 - od) / 120;
            }
        }
        gl = std::hypot(gx, gz);
        if (gl > 1e-3f) it.moveX = gx / std::max(gl, 1.0f), it.moveZ = gz / std::max(gl, 1.0f);
        return it;
    }
    it.face = true;
    it.faceYaw = std::atan2(dx, dz);
    if (target && target->appearing) return it;  // wait out appear_respawn invincibility
    const bool inAttack = IsAttack(f.act.Name()) && !f.act.Finished();
    if (!inAttack && f.swings >= 3) {
        f.guardTimer = kGuardTime;
        f.swings = 0;
    }
    if (f.guardTimer > 0) {
        f.guardTimer -= dt;
        it.guard = true;
    } else if (inAttack) {
        if (f.combo < 3) it.attack = true;  // finish the chain
    } else {
        // New chains start with probability BotAttackFrequency per 0.5 s decision (GameEnvironment seedSetting_
        // SinglePlay 0.5, MultiPlay 1; the decision interval and probabilistic use are INFERRED).
        f.decideTimer -= dt;
        if (f.decideTimer <= 0) {
            f.decideTimer = 0.5f;
            f.willAttack = std::uniform_real_distribution<float>(0, 1)(rng_) < botAttackFrequency_;
        }
        it.attack = f.willAttack;
    }
    if (ranged) {  // shooters do not guard: from range they hold the shot button instead of swinging
        const bool distant = target && std::hypot(target->pos.x - f.pos.x, target->pos.z - f.pos.z) > 400;
        it.guard = distant && it.attack;
        if (distant) it.attack = false;
    }
    return it;
}

void Game::ResolveHits(Fighter& a) {
    if (a.act.ActiveHits().empty()) return;
    if (a.act.HitSerial() != a.lastHitSerial) {  // each Hit command strikes each target once
        a.lastHitSerial = a.act.HitSerial();
        a.struck.clear();
        a.struckGimmicks.clear();
    }
    for (const std::string& name : a.act.ActiveHits())
        if (const HitDef* hit = combat_.Hit(name); hit && !hit->bullet) ResolveHit(a, *hit);
}

void Game::ResolveHit(Fighter& a, const HitDef& h) {
    const HitDef* hit = &h;
    XMFLOAT3 at;
    const int joint = hit->bone.empty() ? -1 : a.skinner->JointIndex(hit->bone);
    if (joint >= 0 && size_t(joint) < a.joints.size()) {
        // boneName_ + trans_: the volume follows the weapon bone (e.g. H_DSpin01 on RightWeapon, trans_ 15,40,45),
        // posed the same way as the attached weapon models. INFERRED: trans_ is in the bone's attach space.
        const XMMATRIX world = XMMatrixRotationY(a.heading) * XMMatrixTranslation(a.pos.x, a.pos.y, a.pos.z);
        const XMMATRIX bone = a.skinner->Attach(joint, a.joints[joint]) * world;
        XMStoreFloat3(&at, XMVector3Transform(XMVectorSet(hit->trans.x + hit->center.x, hit->trans.y + hit->center.y,
                                                          hit->trans.z + hit->center.z, 1), bone));
    } else {
        // center_ in character space (x right, y up, z forward).
        const float s = std::sin(a.heading), c = std::cos(a.heading);
        at = {a.pos.x + hit->center.x * c + hit->center.z * s, a.pos.y + hit->center.y,
              a.pos.z - hit->center.x * s + hit->center.z * c};
    }
    for (auto& dp : fighters_) {
        Fighter& d = *dp;
        if (&d == &a || d.team == a.team || d.state != State::Alive || d.appearing || !d.act.Damageable() ||
            d.act.HitState() == "INVINCIBLE" ||
            std::find(a.struck.begin(), a.struck.end(), &d) != a.struck.end())
            continue;
        // ESTIMATE: the defender's hurt volume is the movement capsule.
        const float cy = std::clamp(at.y, d.pos.y, d.pos.y + kHeight);
        const float dist = std::sqrt((at.x - d.pos.x) * (at.x - d.pos.x) + (at.y - cy) * (at.y - cy) +
                                     (at.z - d.pos.z) * (at.z - d.pos.z));
        if (dist > hit->radius + kRadius) continue;
        a.struck.push_back(&d);
        ApplyHit(a, d, *hit, at, std::max(0.0f, dist - kRadius));
    }
    DamageGimmicks(a, *hit, at);
}

void Game::ApplyHit(Fighter& a, Fighter& d, const HitDef& hit, const XMFLOAT3& at, float dist) {
    // Damage = DamagePower(attack level, defence level) x damageRate_ (x backAttackCoef_ from behind);
    // a frontal guard scales it by GuardDamageCoef(guard level, damage). Interpretation: FIDELITY_LEDGER.md.
    // attribute_ MAGIC uses MagicDamageAttackLvl / MagicDamageDefenseLvl / GuardMagicLvl on the same grids
    // (INFERRED: PlayerDamageParam has a single DamagePower grid).
    const bool magic = hit.attribute == "MAGIC";
    const float attackLvl = a.furyTime > 0 ? std::max(a.stats.damageAttack, furyDamageAttackLvl_) : a.stats.damageAttack;
    float damage = combat_.DamagePower(magic ? a.stats.magicAttack : attackLvl,
                                       magic ? d.stats.magicDefense : d.stats.damageDefense) * hit.damageRate;
    const float rel = WrapAngle(std::atan2(a.pos.x - d.pos.x, a.pos.z - d.pos.z) - d.heading);
    const bool back = std::fabs(rel) > 90 * kDeg;
    if (back) damage *= combat_.backAttackCoef;
    const bool guarded = d.act.HitState() == "GUARD" && !back;
    if (&a == &player() && !guarded) PostMission("MESSAGE_PLAYER_SUCCESS_ATTACK");
    if (&d == &player() && guarded) PostMission("MESSAGE_PLAYER_SUCCESS_GUARD");
    const float guardLvl = d.superGuardTime > 0 ? std::max(d.stats.guard, superGuardLvl_) : d.stats.guard;
    if (guarded) damage *= combat_.GuardCoef(magic ? d.stats.guardMagic : guardLvl, damage);
    damage *= damageTaken_[int(d.team)];  // difficulty_ (1 unless --difficulty is given)
    damage *= magic ? d.resistMagic : d.resistPhysics;  // robot prototypes_ resist* (as for gates); 1 otherwise
    {  // equipment buffs (INFERRED: Vs<family> multiplies damage dealt; *DamageDefRate reduces damage taken)
        const int fam = d.cls == "cleric" || d.cls == "engineer" ? 1 : d.cls == "mage" || d.cls == "sylph" ? 2 : 0;
        damage *= a.buffs.vs[fam];
        damage *= 1 - std::clamp(magic ? d.buffs.magicDef : d.buffs.physDef, 0.0f, 0.95f);
    }
    d.hp = std::max(0.0f, d.hp - damage);
    d.flash = damageColorTime_;
    // An enchanted weapon's melee hits (and its Super Enchant Attack) show the element's hit effect E_enc<element>_hit
    // (Senf01c / Senl01c / Senw01c / Seni01c); a Wind-enchanted weapon also makes the target stagger (TXCMA01061 "Your
    // attack can make the enemy stagger!"). Effect at the hit point and the Wind stagger rate are INFERRED.
    const std::string& aAct = a.act.Name();
    const bool enchantedMelee = a.enchantTime > 0 && ((IsAttack(aAct) && !IsShot(aAct)) || aAct.rfind("enc_", 0) == 0);
    if (enchantedMelee) {
        static const std::map<std::string, std::string> kHitFx = {
            {"SKILL_M_ENCHANT_FIRE", "E_encfire_hit"}, {"SKILL_M_ENCHANT_LIGHTNING", "E_enclight_hit"},
            {"SKILL_M_ENCHANT_WIND", "E_encwind_hit"}, {"SKILL_M_ENCHANT_ICE", "E_encice_hit"}};
        if (auto it = kHitFx.find(a.enchantKind); it != kHitFx.end()) {
            if (!effectsLoaded_) UpdateEffects(0);
            const Json& e = effectParam_[it->second];
            SpawnEffect(e["effectName_"].String(), at, a.heading, float(e["scale_"].Number(1)), float(e["timeScale_"].Number(1)));
        }
    }
    const bool windStagger = enchantedMelee && a.enchantKind == "SKILL_M_ENCHANT_WIND";
    d.sinceDamage = 0;
    std::printf("hit: %s %s %s -> %s %.2f damage (%s%s), hp %.1f/%.0f\n", a.name.c_str(), a.act.Name().c_str(),
                hit.name.c_str(), d.name.c_str(), damage, back ? "back" : "front", guarded ? ", guarded" : "", d.hp,
                d.stats.hpMax);
    d.combo = 0;
    d.attackBuffer = {};
    d.building = false;
    if (d.hp <= 0) {
        d.state = State::Dying;
        d.stateTime = 0;
        d.respawnTimer.Start(RebirthTime(d));
        ++kills_[int(a.team)];
        ++a.kills;
        // KillEnemyLow/Mid/Hig by the victim's level band (ConditionParam0..1: 1-2, 3-4, 5). INFERRED band meaning.
        for (const char* ev : {"KillEnemyLow", "KillEnemyMid", "KillEnemyHig"})
            if (auto it = expEvents_.find(ev); it != expEvents_.end() && d.level >= it->second.cond0 && d.level <= it->second.cond1) {
                AddExp(a, ev);
                break;
            }
        ++d.deaths;
        StartAction(d, "die");
        std::printf("%s was defeated by %s\n", d.name.c_str(), a.name.c_str());
        defeats_.push_back({a.name, a.team == Team::White, d.name, d.team == Team::White});
        d.lastKiller = a.name;
        if (&a == &player()) PostMission("MESSAGE_PLAYER_KILL_JOB_ANY");
        if (&a == &player() && (hit.name.rfind("H_Ballista", 0) == 0 || hit.name.rfind("H_catapult", 0) == 0))
            PostMission("MESSAGE_PLAYER_KILL_BY_GIMMICK");  // a siege weapon's shell (mission02 ballista step)
        if (d.scriptId >= 0) FireMission("target", d.scriptId), FireMission("standby", d.scriptId);
        {
            std::wstring line = strings_.Get("TXHML00001");
            auto sub = [&](const std::wstring& tok, const std::wstring& v) {
                if (const size_t at = line.find(tok); at != std::wstring::npos) line.replace(at, tok.size(), v);
            };
            sub(L"[Player1GamerTag]", LogName(a));
            sub(L"[Player2GamerTag]", LogName(d));
            Log(line);
        }
    } else if (guarded) {
        StartAction(d, "guard_damage_back");  // ASSUMPTION: the guard push-back reaction
    } else if (d.act.HitState() != "STRONG") {  // STRONG (super armour) takes damage without a reaction
        const float r = std::fabs(rel);
        const char* dir = r <= 45 * kDeg ? "front" : r >= 135 * kDeg ? "back" : rel > 0 ? "right" : "left";
        // Reaction zones by distance from the hit centre (PlayerHitParam fields, INFERRED semantics):
        // superBlowRadius_ -> super_blownoff (superBlowRate_), blowRadius_ -> blownoff (blowRate_),
        // stumbleRadius_ (or kind DAMAGE_REEL, or a stumbleRate_ without radius) -> reel_<dir> (stumbleRate_);
        // DAMAGE_FAINT -> faint for faintTime_; otherwise damage_<dir>. Pushes point away from the hit centre.
        float kx = d.pos.x - at.x, kz = d.pos.z - at.z;
        if (std::hypot(kx, kz) < 1) kx = d.pos.x - a.pos.x, kz = d.pos.z - a.pos.z;
        const float kl = std::max(1.0f, std::hypot(kx, kz));
        kx /= kl, kz /= kl;
        const bool superBlow = hit.superBlowRadius > 0 && dist <= hit.superBlowRadius;
        const bool stumble = (hit.stumbleRadius > 0 && dist <= hit.stumbleRadius) || hit.kind == "DAMAGE_REEL" ||
                             (hit.stumbleRadius <= 0 && hit.stumbleRate > 0) || windStagger;
        if (superBlow || (hit.blowRadius > 0 && dist <= hit.blowRadius)) {
            // Native blownoff entry (0x6B3000): vertical speed (300 x p + 1600) units/s; while rising the update
            // (0x6B3190) cancels half of gravity. p = blowRate_ / superBlowRate_ (INFERRED: the state's +0x3C
            // parameter). Horizontal speed reelSpeed_ x p is a PLACEHOLDER.
            const float p = superBlow ? hit.superBlowRate : hit.blowRate;
            StartAction(d, superBlow && d.actions->Find("super_blownoff") ? "super_blownoff" : "blownoff");
            d.blown = true;
            d.airTime = 0, d.apex = 0, d.blowFrom = d.pos;
            d.onGround = false;
            d.vel.y = 300 * p + 1600;
            d.knock = {kx * reelSpeed_ * p, 0, kz * reelSpeed_ * p};
            d.faintTimer = 0;
        } else if (stumble) {
            StartAction(d, std::string("reel_") + dir);
            // Sha00DamageReel* clips loop (CharacterModelDetail isLoop_), so the reel ends natively; PLACEHOLDER:
            // one play of the clip.
            const Clip* reel = d.act.clip();
            d.reelTimer = reel && reel->frames > 1 ? float(reel->frames - 1) / 30.0f : 0.5f;
            // Stumble push: reelSpeed_ x stumbleRate_ (blowRate_ if absent) until the reel action ends (INFERRED).
            // (Wind enchant stagger without its own rate: H_enc_wind_attack_01 stumbleRate_ 1, ESTIMATE.)
            const float rate = hit.stumbleRate > 0 ? hit.stumbleRate : windStagger ? 1.0f : hit.blowRate;
            d.knock = {kx * reelSpeed_ * rate, 0, kz * reelSpeed_ * rate};
        } else if (hit.kind == "DAMAGE_FAINT") {
            StartAction(d, "faint");
            d.faintTimer = faintTime_;
        } else {
            StartAction(d, std::string("damage_") + dir);
        }
        std::printf("reaction: %s %s\n", d.name.c_str(), d.act.Name().c_str());
    }
}

void Game::SetFighterVisible(Fighter& f, bool visible) {
    renderer_->SetMeshVisible(f.bodyMesh, visible);
    for (const auto& part : f.parts) renderer_->SetMeshVisible(part.mesh, visible);
    if (f.hammerVisual >= 0) renderer_->SetMeshVisible(f.hammerMeshes[f.hammerVisual], false);
    f.hammerVisual = -1;
}

void Game::PoseFighter(Fighter& f) {
    f.skinner->Pose(f.act.clip(), f.act.PoseFrame(), f.skinPos, f.skinNrm, &f.joints);
    renderer_->UpdateVertices(f.bodyMesh, f.skinPos, f.skinNrm);
    // appear_respawn: invisible until frame 4, then scale (0, 1.25, 0) -> (1, 1, 1) over 15 frames.
    float sx = 1, sy = 1;
    if (f.appearing) {
        float t = std::clamp((f.stateTime * 30 - kAppearDelay) / kAppearFrames, 0.0f, 1.0f);
        sx = t;
        sy = 1.25f + (1.0f - 1.25f) * t;
    }
    const XMMATRIX world = XMMatrixScaling(sx, sy, sx) * XMMatrixRotationY(f.heading) *
                           XMMatrixTranslation(f.pos.x, f.pos.y, f.pos.z);
    renderer_->SetMeshWorld(f.bodyMesh, world);
    // damageRecvColor_ for damageColorTime_ after a hit.
    const XMFLOAT4 tint = {damageColor_.x, damageColor_.y, damageColor_.z, f.flash > 0 ? 0.6f : 0.0f};
    renderer_->SetMeshTint(f.bodyMesh, tint);
    int hammer = -1;
    if (f.state == State::Alive && f.building && f.buildSite < 0 && f.act.Name() == "manufacture_monument") {
        // INFERRED: Construction Speed Up selects gold. The native model IDs are known but its selection branch is open.
        const int variant = f.buffs.construct > 0 ? 1 : 0;
        if (f.hammerMeshes[variant] != SIZE_MAX) hammer = variant;
    }
    XMMATRIX weaponWorld = world;
    for (const auto& p : f.parts) {
        const XMMATRIX partWorld = f.skinner->Attach(p.joint, f.joints[p.joint]) * world;
        renderer_->SetMeshWorld(p.mesh, partWorld);
        renderer_->SetMeshTint(p.mesh, tint);
        if (p.mesh == f.weaponMesh) weaponWorld = partWorld;
    }
    if (hammer >= 0) {
        renderer_->SetMeshWorld(f.hammerMeshes[hammer], weaponWorld);
        renderer_->SetMeshTint(f.hammerMeshes[hammer], tint);
    }
    if (f.hammerVisual != hammer) {
        if (f.hammerVisual >= 0) renderer_->SetMeshVisible(f.hammerMeshes[f.hammerVisual], false);
        renderer_->SetMeshVisible(f.weaponMesh, hammer < 0);
        const size_t before = effectsSpawned_;
        if (hammer >= 0) {
            renderer_->SetMeshVisible(f.hammerMeshes[hammer], true);
            XMFLOAT3 hand;
            XMStoreFloat3(&hand, XMVector3TransformCoord(XMVectorZero(), weaponWorld));
            SpawnEffect("Csmo02c", hand, f.heading);  // shipped smoke; exact native swap effect is unconfirmed
        }
        if (!f.bot && std::getenv("HW_TRACE_ACTIONS"))
            std::printf("tower prop: %s (puffs %zu)\n", hammer < 0 ? "weapon" : kBuildHammerModels[hammer],
                        effectsSpawned_ - before);
        f.hammerVisual = hammer;
    }
}

std::wstring Game::Status() const {
    const Fighter& p = player();
    std::wstring s = std::wstring(L"PLAY  ") + (team_ == Team::White ? L"White" : L"Black") + L" team   HP " +
                     std::to_wstring(int(std::ceil(p.hp))) + L"/" + std::to_wstring(int(p.stats.hpMax)) + L"  AP " +
                     std::to_wstring(int(p.ap)) + L"/" + std::to_wstring(int(p.stats.apMax)) + L"  Lv" +
                     std::to_wstring(p.level) + L" (" + std::to_wstring(int(p.exp)) + L" exp)   ";
    for (int i = 0; i < 3; ++i)
        if (p.skill[i])
            s += L"[" + std::to_wstring(i + 1) + L"] " + std::wstring(p.skill[i]->name.begin(), p.skill[i]->name.end()) +
                 (p.cooldown[i] > 0 ? L" (" + std::to_wstring(int(std::ceil(p.cooldown[i]))) + L")" : L"") + L"   ";
    const int left = int(std::ceil(std::max(matchTime_, 0.0f)));
    s += std::to_wstring(left / 60) + (left % 60 < 10 ? L":0" : L":") + std::to_wstring(left % 60) + L"   ";
    if (!matchStarted_)
        s += L"<font color=\"#ffd040\">Match starts in " + std::to_wstring(int(std::ceil(countdown_))) + L"</font>   ";
    for (const auto& m : monuments_) {
        if (m.castle) continue;
        s += L"Tower " + std::to_wstring(m.number) + L": " +
             (m.owner == Team::White ? L"White" : m.owner == Team::Black ? L"Black" : L"neutral") + L"   ";
    }
    s += L"\nCastles:";
    for (const auto& m : monuments_)
        if (m.castle)
            s += std::wstring(m.owner == Team::White ? L" White " : L" Black ") + std::to_wstring(int(std::ceil(m.hp))) +
                 L"/" + std::to_wstring(int(m.buildPoint));
    for (const auto& g : gates_)
        if (g->hp < g->hpMax)
            s += std::wstring(g->team == Team::White ? L"   White gate " : L"   Black gate ") +
                 (g->broken ? std::wstring(L"broken") : std::to_wstring(int(std::ceil(g->hp))) + L"/" + std::to_wstring(int(g->hpMax)));
    for (size_t i = 1; i < fighters_.size(); ++i) {
        const Fighter& o = *fighters_[i];
        const float d = std::hypot(o.pos.x - p.pos.x, o.pos.z - p.pos.z);
        if (o.state == State::Dead || d > 3000) continue;
        s += L"\n<font color=\"#ff8060\">" + std::wstring(o.name.begin(), o.name.end()) + L"  HP " +
             std::to_wstring(int(std::ceil(o.hp))) + L"/" + std::to_wstring(int(o.stats.hpMax)) + L"</font>";
    }
    if (p.building) {
        for (const auto& m : monuments_) {
            if (m.castle || std::hypot(m.pos.x - p.pos.x, m.pos.z - p.pos.z) > kTowerInteractRadius) continue;
            s += std::wstring(L"\nBuilding tower ") +
                 std::to_wstring(m.number) + L": " + std::to_wstring(int(100 * m.progress / m.buildPoint)) + L"%";
        }
    }
    s += L"\n[WASD move, left click attack, hold Space guard, hold E build a tower, right-drag orbit, wheel zoom, "
         L"K debug: die]";
    return s;
}

Game::HudSnapshot Game::Hud() const {
    HudSnapshot s;
    const Fighter& p = player();
    s.hp = p.hp, s.hpMax = p.stats.hpMax, s.ap = p.ap, s.apMax = p.stats.apMax, s.exp = p.exp, s.level = p.level;
    s.alive = p.state != State::Dead;
    s.seconds = int(std::ceil(std::max(matchTime_, 0.0f)));
    for (int i = 0; i < 6; ++i) s.levelExp[i] = levelExp_[i];
    for (int c = 0; c < 3; ++c) {
        s.selected[c] = p.selected[c];
        for (size_t i = 0; i < p.learned[c].size() && i < 3; ++i) {
            const SkillDef* k = p.learned[c][i];
            s.skill[c][i] = k->name;
            auto it = p.recast.find(k);
            const float left = it != p.recast.end() ? it->second : 0;
            float r = k->coolTime > 0 ? 1 - left / k->coolTime : 1;
            if (!s.alive || p.ap < EffectiveCost(p, *k)) r = 0;  // 63B170: AP >= effective cost
            s.ready[c][i] = r;
        }
    }
    return s;
}

Game::SpellMarker Game::PlayerSpellMarker() const {
    const Fighter& p = player();
    SpellMarker m;
    if (p.activeSkill && p.activeSkill->kind.rfind("SKILL_M_ENCHANT_", 0) == 0 && p.act.Name() == p.activeSkill->castLoop &&
        p.enchantPick >= 0 && size_t(p.enchantPick) < fighters_.size()) {  // the ally the enchant will go to (ESTIMATE look)
        const Fighter& o = *fighters_[p.enchantPick];
        m.on = true, m.pos = o.pos, m.radius = 110, m.color = 0x60c8ff;
        return m;
    }
    if (!p.aiming || !p.activeSkill || p.act.Name() != p.activeSkill->castLoop || !p.cursorMoved) return m;
    const HitDef* h = p.activeSkill->kind == "SKILL_M_LIGHTNING_STRIKE" ? combat_.Hit("H_lightning_strike") : nullptr;
    m.on = true, m.pos = p.cursor, m.radius = h ? h->radius : 300;
    return m;
}

float Game::PlayerCursorDistance() const {
    const Fighter& p = player();
    if (!p.aiming || !p.cursorMoved) return -1;
    return std::hypot(p.cursor.x - p.pos.x, p.cursor.z - p.pos.z);
}

std::vector<Game::NameTagWorld> Game::NameTags() const {
    // Colours: the recovered name rule shared with the kill log (own f0f020, own team 2dc6ff, other team ff5c5c).
    // Shown within 3000 units of the player (ESTIMATE); the bar when HP is below maximum, not for the player (the HUD
    // shows it). Anchor 200 above the feet (MEASURED APPROXIMATION from Revival's "synres" label, rv_s4.png).
    std::vector<NameTagWorld> out;
    const Fighter& me = player();
    for (const auto& f : fighters_) {
        if (f->state != State::Alive || f->piloting >= 0) continue;
        if (std::hypot(f->pos.x - me.pos.x, f->pos.z - me.pos.z) > 3000) continue;
        const bool self = f.get() == &me;
        const uint32_t color = self ? 0xf0f020 : f->team == me.team ? 0x2dc6ff : 0xff5c5c;
        const std::string& n = f->name;
        float hp = -1;
        if (!self && f->stats.hpMax > 0 && f->hp < f->stats.hpMax) hp = f->hp / f->stats.hpMax;
        out.push_back({{f->pos.x, f->pos.y + (f->robot ? 520.0f : 200.0f), f->pos.z}, std::wstring(n.begin(), n.end()), color, hp});
    }
    return out;
}

std::wstring Game::CenterText() const {
    const Fighter& p = player();
    // The game set banner plays first (HUD WonSet 189 / LostSet 269 frames at 60/s); the rebuilt panel follows it.
    const double bannerTime = drawn_ ? 0.0 : winner_ == team_ ? 189.0 / 60 : 269.0 / 60;
    if (MatchOver() && matchEndClock_ >= 0 && runClock_ - matchEndClock_ < bannerTime) return {};
    if (MatchOver()) {
        // Rebuilt result panel with the original strings: TXMRT00001 "Result", TXMRT00054/55 "Win"/"Lose",
        // TXMRT00009 Kills, 00010 Deaths, 00011 Towers destroyed. Layout is new (UI_result movie not decoded);
        // there is no "draw" string in the data. Score, rank and items are not computed yet.
        std::wstring s = L"<font color=\"#ffd040\">" + strings_.Get("TXMRT00001") + L"</font>   ";
        if (drawn_) s += L"Draw";
        else s += winner_ == team_ ? L"<font color=\"#ffd040\">" + strings_.Get("TXMRT00054") + L"</font>"
                                   : L"<font color=\"#ff8060\">" + strings_.Get("TXMRT00055") + L"</font>";
        s += L"\n" + strings_.Get("TXMRT00009") + L" / " + strings_.Get("TXMRT00010") + L" / " +
             strings_.Get("TXMRT00011") + L"\n";
        for (Team t : {team_, team_ == Team::White ? Team::Black : Team::White})
            for (const auto& f : fighters_) {
                if (f->team != t) continue;
                const std::wstring name(f->name.begin(), f->name.end());
                s += (t == team_ ? L"<font color=\"#a0d0ff\">" : L"<font color=\"#ffb0a0\">") + name + L"</font>  " +
                     std::to_wstring(f->kills) + L" / " + std::to_wstring(f->deaths) + L" / " +
                     std::to_wstring(f->towersDestroyed) + L"\n";
            }
        return s;
    }
    if (p.state != State::Dead) return {};
    std::wstring s = strings_.Get("TXMRE00101") + L"\n";  // "Choose the tower to respawn."
    auto opts = RespawnOptions(p.team);
    for (size_t i = 0; i < opts.size(); ++i) {
        std::wstring label = opts[i]->castle ? L"Castle" : L"Tower " + std::to_wstring(opts[i]->number);
        s += (i == p.respawnChoice ? L"<font color=\"#ffd040\">> " : L"   ") + std::to_wstring(i + 1) + L"  " + label +
             (i == p.respawnChoice ? L"</font>" : L"") + L"\n";
    }
    s += L"\n" + std::to_wstring(p.respawnTimer.Seconds()) + L"   [1-9 / Tab select]";
    return s;
}

std::vector<Ui::MapMarker> Game::MapMarkers() const {
    auto uv = [](const XMFLOAT3& p) { return std::pair{0.5f + p.x / 65536.0f, 0.5f + p.z / 65536.0f}; };
    auto teamColor = [](Team t) { return t == Team::White ? 0xf0f0ffu : t == Team::Black ? 0x303040u : 0xa0a0a0u; };
    std::vector<Ui::MapMarker> out;
    for (const auto& m : monuments_) {
        if (!m.castle && m.owner == Team::None) continue;  // unbuilt towers are not shown
        auto [u, v] = uv(m.pos);
        out.push_back({u, v, teamColor(m.owner), m.castle ? 7.0f : 5.0f});
    }
    for (const auto& f : fighters_) {
        if (f->state != State::Alive) continue;
        auto [u, v] = uv(f->pos);
        const bool self = f.get() == &player();
        out.push_back({u, v, self ? 0xffd040u : f->team == team_ ? 0x40a0ffu : 0xff4040u, self ? 4.5f : 3.0f});
    }
    if (player().aiming && player().activeSkill) {  // spell cursor
        auto [u, v] = uv(player().cursor);
        out.push_back({u, v, 0xff80ffu, 6.0f});
    }
    return out;
}

std::vector<Game::MapIconInfo> Game::MapIcons() const {
    auto uv = [](const XMFLOAT3& p) { return std::pair{0.5f + p.x / 65536.0f, 0.5f + p.z / 65536.0f}; };
    std::vector<MapIconInfo> out;
    for (const auto& m : monuments_) {
        if (!m.castle && m.owner == Team::None) continue;  // unbuilt towers: not shown (INFERRED, as before)
        const char side = m.owner == team_ ? 'B' : m.owner == Team::None ? 'T' : 'R';
        auto [u, v] = uv(m.pos);
        // Sizes s / m / l exist; m used (INFERRED).
        out.push_back({std::string(m.castle ? "mapI_cas_" : "mapI_monu_") + side + "m", u, v, m.castle});
    }
    const Fighter& p = player();
    for (const auto& f : fighters_) {
        if (f.get() == &p || f->state != State::Alive) continue;
        auto [u, v] = uv(f->pos);
        out.push_back({f->team == team_ ? "mapI_friend_blue" : "mapI_army_red", u, v, false});
    }
    if (p.state == State::Alive) {
        auto [u, v] = uv(p.pos);
        out.push_back({"mapI_me", u, v, false});
    }
    return out;
}

std::vector<int> Game::TowerStates() const {
    std::vector<const Monument*> towers;
    for (const auto& m : monuments_)
        if (!m.castle) towers.push_back(&m);
    std::sort(towers.begin(), towers.end(), [](auto* a, auto* b) { return a->number < b->number; });
    std::vector<int> out;
    for (const Monument* m : towers) out.push_back(m->owner == Team::None ? 0 : m->owner == team_ ? 1 : 2);
    return out;
}

std::pair<float, float> Game::MinimapCentre() const {
    const Fighter& p = player();
    const Fighter& view = p.piloting >= 0 ? *fighters_[p.piloting] : p;
    return {0.5f + view.pos.x / 65536.0f, 0.5f + view.pos.z / 65536.0f};
}

void Game::Log(const std::wstring& line) {
    // scr_SetEnableTacticalMessageLog(SCR_MESSAGE_LOG_*, false): the script's switches by message text.
    if (mission_) {
        static const std::pair<const char*, const char*> kKeys[] = {
            {"SCR_MESSAGE_LOG_SUICIDE", "TXHML00002"}, {"SCR_MESSAGE_LOG_REMAINING_TIME_05", "TXHML00007"},
            {"SCR_MESSAGE_LOG_REMAINING_TIME_01_WIN", "TXHML00008"}, {"SCR_MESSAGE_LOG_REMAINING_TIME_01_LOSE", "TXHML00009"},
            {"SCR_MESSAGE_LOG_REMAINING_TIME_01_EVEN", "TXHML00010"},
            {"SCR_MESSAGE_LOG_ENEMY_INVADING_TO_UNION_CASTLE", "TXHML00011"},
            {"SCR_MESSAGE_LOG_UNION_INVADING_TO_ENEMY_CASTLE", "TXHML00012"}};
        for (const auto& [c, key] : kKeys) {
            const std::wstring t = strings_.Get(key);
            const std::wstring head = t.substr(0, std::min<size_t>(t.find(L'['), 12));
            if (disabledLogs_.count(mission_->Constant(c)) && !head.empty() && line.find(head) != std::wstring::npos) return;
        }
    }
    log_.push_back(line);
    std::string u;
    for (wchar_t c : line) u += c < 128 ? char(c) : '?';
    std::printf("log: %s\n", u.c_str());
}

// 716780: own name f0f020, the viewer's team 2dc6ff, the other team ff5c5c (docs/NATIVE_UI_REQUESTS_1_5.md section 2).
std::wstring Game::LogName(const Fighter& f) const {
    const wchar_t* color = &f == &player() ? L"f0f020" : f.team == team_ ? L"2dc6ff" : L"ff5c5c";
    return std::wstring(L"<font color=\"#") + color + L"\">" + std::wstring(f.name.begin(), f.name.end()) + L"</font>";
}

std::wstring Game::LogTemplate(const char* key, int a, int b) const {
    std::wstring line = strings_.Get(key);
    for (int v : {a, b})
        if (const size_t at = line.find(L"%d"); at != std::wstring::npos) line.replace(at, 2, std::to_wstring(v));
    return line;
}

// The time and approach messages. Event choice and thresholds are INFERRED from the strings (the native producer is
// open): "5 minutes left" / "1 minute left" when the clock crosses 300 / 60 s, the one-minute wording by tower count
// (TXHML00008 ahead, 00009 behind, 00010 level); "the enemy approaches your castle" / "your allies are nearing the
// enemy castle" when a fighter comes within 3000 units of a castle, at most every 30 s per castle.
void Game::UpdateLog(float dt) {
    for (auto& [k, t] : logThrottle_) t -= dt;
    if (!logFive_ && matchTime_ <= 300) logFive_ = true, Log(strings_.Get("TXHML00007"));
    if (!logOne_ && matchTime_ <= 60) {
        logOne_ = true;
        int mine = 0, theirs = 0;
        for (const auto& m : monuments_)
            if (!m.castle && m.owner != Team::None) (m.owner == team_ ? mine : theirs)++;
        Log(strings_.Get(mine > theirs ? "TXHML00008" : mine < theirs ? "TXHML00009" : "TXHML00010"));
    }
    for (const auto& m : monuments_) {
        if (!m.castle || m.owner == Team::None) continue;
        const bool ours = m.owner == team_;
        for (const auto& f : fighters_) {
            if (f->state != State::Alive || f->team == m.owner) continue;
            if (std::hypot(f->pos.x - m.pos.x, f->pos.z - m.pos.z) > 3000) continue;
            float& t = logThrottle_[&m];
            if (t <= 0) {
                Log(strings_.Get(ours ? "TXHML00011" : "TXHML00012"));
                t = 30;
            }
            break;
        }
    }
}

Game::SelectSnapshot Game::Select() const {
    auto uv = [](const XMFLOAT3& p) { return std::pair{0.5f + p.x / 65536.0f, 0.5f + p.z / 65536.0f}; };
    SelectSnapshot s;
    const Fighter& p = player();
    for (const auto& f : fighters_) {
        SelectSnapshot::Chara c;
        c.name = f->name, c.cls = f->cls, c.friendly = f->team == team_, c.alive = f->state != State::Dead && f->state != State::Dying;
        c.bot = f->bot, c.self = f.get() == &p, c.level = f->level, c.kills = f->kills, c.deaths = f->deaths;
        std::tie(c.u, c.v) = uv(f->pos);
        s.charas.push_back(c);
    }
    for (const auto& m : monuments_) {
        SelectSnapshot::Building b;
        b.tag = m.tag, b.castle = m.castle, b.number = m.number;
        b.team = m.owner == Team::None ? 2 : m.owner == team_ ? 0 : 1;
        std::tie(b.u, b.v) = uv(m.pos);
        s.buildings.push_back(b);
    }
    s.respawnTimer = float(p.respawnTimer.Seconds());
    s.seconds = int(std::ceil(std::max(matchTime_, 0.0f)));
    s.murderer = p.lastKiller, s.cls = p.cls;
    return s;
}

void Game::ChangePlayerClass(const std::string& cls) {
    Fighter& old = player();
    SetFighterVisible(old, false);
    const int savedLevel = playerLevel_;
    playerLevel_ = old.level;
    auto nf = BuildFighter(old.team, false, dataDir_, cls, nullptr);  // the class's starting equipment (loadouts are per class: open)
    playerLevel_ = savedLevel;
    nf->name = old.name, nf->kills = old.kills, nf->deaths = old.deaths, nf->towersDestroyed = old.towersDestroyed;
    nf->exp = old.exp, nf->lastSpawnTag = old.lastSpawnTag, nf->lastKiller = old.lastKiller;
    nf->state = State::Dead, nf->respawnTimer = old.respawnTimer, nf->respawnChoice = old.respawnChoice;
    SetFighterVisible(*nf, false);
    std::printf("class change: %s %s -> %s (Lvl%d)\n", old.name.c_str(), old.cls.c_str(), cls.c_str(), nf->level);
    fighters_[0] = std::move(nf);
}

void Game::InitPreview(Renderer& renderer, const std::filesystem::path& dataDir) {
    renderer_ = &renderer;
    team_ = Team::White;
    dataDir_ = dataDir;
    strings_.Load(dataDir, "en");
    combat_.Load(dataDir);
    LoadSkills(dataDir);
    LoadLevelUp(dataDir);
    for (const char* file : {"player.bres", "tplayer.bres"}) {
        Bres motion = LoadBres(dataDir / "motion" / file);
        for (const auto& e : motion.entries) {
            std::filesystem::path p(e.name);
            if (Lower(p.extension().string()) != ".rra") continue;
            Clip c = ParseClip(e.data);
            c.name = e.name;
            clips_.emplace(p.stem().string(), std::move(c));
        }
    }
}

DdsImage Game::LoadoutPreview(const std::string& cls, const std::map<std::string, std::string>& equip, uint32_t w, uint32_t h) {
    std::string key = cls;
    for (const auto& [slot, id] : equip) key += "|" + slot + "=" + id;
    auto& f = loadoutPreviews_[key];
    if (!f) {
        const auto rngState = rng_;
        f = BuildFighter(team_, false, dataDir_, cls, &equip);
        rng_ = rngState;
        f->pos = {0, -50000, 0};
        f->heading = 0;
        StartAction(*f, "stand");
    }
    PoseFighter(*f);
    std::vector<size_t> meshes = {f->bodyMesh};
    for (const auto& part : f->parts) meshes.push_back(part.mesh);
    renderer_->SetMeshVisible(f->bodyMesh, false);
    for (const auto& part : f->parts) renderer_->SetMeshVisible(part.mesh, false);
    return renderer_->RenderMeshes(meshes, {f->pos.x, f->pos.y + 50, f->pos.z}, 0, 6, 620, w, h);
}

DdsImage Game::ClassPreview(const std::string& cls, uint32_t w, uint32_t h) {
    auto& f = previews_[cls];
    if (!f) {
        const auto rngState = rng_;  // a preview must not change the match's random sequence
        f = BuildFighter(team_, false, dataDir_, cls, nullptr);
        rng_ = rngState;
        f->pos = {0, -50000, 0};  // off-stage
        f->heading = 0;
        StartAction(*f, "stand");
    }
    PoseFighter(*f);
    std::vector<size_t> meshes = {f->bodyMesh};
    for (const auto& part : f->parts) meshes.push_back(part.mesh);
    renderer_->SetMeshVisible(f->bodyMesh, false);
    for (const auto& part : f->parts) renderer_->SetMeshVisible(part.mesh, false);
    // Facing the viewer, a little from above, whole body (INFERRED framing; the native preview camera is open).
    return renderer_->RenderMeshes(meshes, {f->pos.x, f->pos.y + 50, f->pos.z}, 0, 6, 620, w, h);
}

int Game::ItemLevelDelta(int level, float min, float l10, float l15, float l30, float l50) {
    // Negative break anchors inherit the preceding anchor (Codex).
    if (l15 < 0) l15 = l10;
    if (l30 < 0) l30 = l15;
    if (l50 < 0) l50 = l30;
    float d = 0;
    if (level <= 7) d = float(level - 1) * (l10 - min) / 10.5f;
    else if (level <= 10) d = (6.0f + 1.5f * float(level - 7)) * (l10 - min) / 10.5f;
    else if (level <= 15) d = (l10 - min) + float(level - 10) * (l15 - l10) / 5.0f;
    else if (level <= 30) d = (l15 - min) + float(level - 15) * (l30 - l15) / 15.0f;
    else d = (l30 - min) + float(std::min(level, 50) - 30) * (l50 - l30) / 20.0f;
    return int(d + (d >= 0 ? 0.5f : -0.5f));  // truncation toward zero after +-0.5
}

int Game::ItemStatRoll(uint32_t seed, int min, int max) {
    if (max <= min) return min;  // no RNG advance
    uint32_t x = seed, y = 0x159A55E5u, z = 0x1F123BB5u, w = 0x05491333u;
    const uint32_t t = x ^ (x << 11);
    x = y, y = z, z = w, w = w ^ (w >> 19) ^ t ^ (t >> 8);
    return min + int((w & 0x7FFFu) % uint32_t(max - min));
}

// Item levels and buffs. Level growth and the seeded roll are the recovered native bands (Codex
// HUD_GAPS_RECOVERY_2026-11-08: A39070 / A3CC40); buff fields add to the matching stats, Vs* / *DamageDefRate /
// CoolTime / MoveSpeed act as described in BuffTotals (combination INFERRED), UseAp / TeamUseAp multiply.
void Game::ApplyGear(Fighter& f, const std::vector<GearPiece>& gear) {
    static const Json items = [this] {
        Json j = LoadJson(dataDir_ / "json" / "item" / "ItemSeedParam.json")["JsonItemParam"]["itemSeedParam_"];
        const Json bot = LoadJson(dataDir_ / "json" / "item" / "ItemSeedParamBOT.json");
        for (const auto& [k, v] : bot.Members())
            for (const auto& [k2, v2] : v.Members())
                if (v2.IsObject()) j.Merge(v2);
        return j;
    }();
    static const Json buffSeed = [this] {
        const Json j = LoadJson(dataDir_ / "json" / "item" / "BuffSeedParam.json");
        for (const auto& [k, v] : j.Members())
            for (const auto& [k2, v2] : v.Members())
                if (v2.IsObject() && v2["Buff_MaxHPUp_02"].IsObject()) return v2;
        return Json();
    }();
    for (const GearPiece& g : gear) {
        const Json& it = items[g.item];
        if (it.IsObject()) {
            // stat = (seeded roll in [Lvl, Lvl_Max) or Lvl) + level delta; the gear's items already carry Lvl, so
            // only the roll's excess over Lvl and the delta are added here.
            auto up = [&](const char* key, float& add) {
                const std::string stem = std::string(key).substr(0, std::string(key).size() - 3);  // "DamageAttack"
                const float min = float(it[key].Number(0));
                const float l10 = float(it[stem + "LvUp_Max"].Number(min));
                const float l15 = float(it[stem + "LvUp_MaxBreak_01"].Number(-1));
                const float l30 = float(it[stem + "LvUp_MaxBreak_02"].Number(-1));
                const float l50 = float(it[stem + "LvUp_MaxBreak_03"].Number(-1));
                if (g.seeded) add += float(ItemStatRoll(g.seed, int(min), int(it[std::string(key) + "_Max"].Number(min))) - int(min));
                if (g.level > 1) add += float(ItemLevelDelta(g.level, min, l10, l15, l30, l50));
            };
            up("DamageAttackLvl", f.itemAttack), up("MagicDamageAttackLvl", f.itemMagicAttack);
            up("DamageDefenseLvl", f.itemDefense), up("MagicDamageDefenseLvl", f.itemMagicDefense);
        }
        for (const std::string& id : g.buffs) {
            const Json& b = buffSeed[id];
            if (!b.IsObject()) continue;
            auto& t = f.buffs;
            t.hpMax += float(b["HpMax"].Number(0)), t.apMax += float(b["ApMax"].Number(0));
            t.attack += float(b["DamageAttackLvl"].Number(0)), t.defense += float(b["DamageDefenseLvl"].Number(0));
            t.magicAttack += float(b["MagicDamageAttackLvl"].Number(0)), t.magicDefense += float(b["MagicDamageDefenseLvl"].Number(0));
            t.guard += float(b["GuardLvl"].Number(0)), t.guardMagic += float(b["GuardMagicLvl"].Number(0));
            t.construct += float(b["ConstructSpeed"].Number(0)), t.gimmickAttack += float(b["GimmickAttackLvl"].Number(0));
            t.hpRecover += float(b["HpRecoverSpeed"].Number(0)), t.apRecover += float(b["ApRecoverSpeed"].Number(0));
            t.moveRate += float(b["MoveSpeed"].Number(0));
            t.vs[0] *= float(b["VsWarrior"].Number(1)), t.vs[1] *= float(b["VsCleric"].Number(1)), t.vs[2] *= float(b["VsMage"].Number(1));
            t.physDef += float(b["PhysicalDamageDefRate"].Number(0)), t.magicDef += float(b["MagicDamageDefRate"].Number(0));
            if (b["CoolTime"].type() == Json::Type::Number) t.coolRate *= float(b["CoolTime"].Number(1));
            t.useAp *= float(b["UseAp"].Number(1)), t.teamUseAp *= float(b["TeamUseAp"].Number(1));
        }
    }
    const float hpFrac = f.stats.hpMax > 0 ? f.hp / f.stats.hpMax : 1;
    f.stats = WithItems(combat_.Stats(f.cls + "Param_", f.level), f);
    f.hp = f.stats.hpMax * hpFrac, f.ap = std::min(f.ap, f.stats.apMax);
    std::printf("gear: %s levels/buffs -> HP %.0f AP %.0f attack %.0f defense %.0f, vs %.2f/%.2f/%.2f, def %.2f/%.2f, cool x%.2f\n",
                f.name.c_str(), f.stats.hpMax, f.stats.apMax, f.stats.damageAttack, f.stats.damageDefense, f.buffs.vs[0],
                f.buffs.vs[1], f.buffs.vs[2], f.buffs.physDef, f.buffs.magicDef, f.buffs.coolRate);
}

std::vector<Game::GearPiece> Game::ProfileGear(const std::string& profile) const {
    std::vector<GearPiece> out;
    const Json& prof = missionJson_["JsonCampaignMission"]["profileDetail_"][profile];
    const Json& items = missionJson_["JsonCampaignMission"]["itemDetail_"];
    for (const char* key : {"EquipWeapon", "EquipShield", "EquipHead", "EquipBody", "EquipAccessory"}) {
        const Json& d = items[prof[key].String()];
        if (!d.IsObject()) continue;
        GearPiece g{d["ItemID"].String(), int(d["Level"].Number(1)), {}};
        for (int i = 0; i < 4; ++i)
            if (const std::string b = d["BuffID_0" + std::to_string(i)].String(); !b.empty()) g.buffs.push_back(b);
        out.push_back(g);
    }
    return out;
}

// A mission's fixed profile: the player rebuilt in that class and equipment, keeping where and how it is.
void Game::ApplyPlayerProfile(const std::string& cls, const std::map<std::string, std::string>& equip) {
    Fighter& old = player();
    SetFighterVisible(old, false);
    const int savedLevel = playerLevel_;
    playerLevel_ = old.level;
    auto nf = BuildFighter(old.team, false, dataDir_, cls, &equip);
    playerLevel_ = savedLevel;
    nf->name = old.name, nf->pos = old.pos, nf->heading = old.heading, nf->state = old.state, nf->kills = old.kills;
    nf->deaths = old.deaths, nf->exp = old.exp, nf->lastSpawnTag = old.lastSpawnTag;
    const bool visible = old.state != State::Dead;
    SetFighterVisible(*nf, visible);
    if (visible) StartAction(*nf, "stand");
    fighters_[0] = std::move(nf);
}

bool Game::SortiePlayer(const std::string& cls, const std::string& tag) {
    if (!PlayerDead()) return false;
    if (!cls.empty() && cls != player().cls) {
        static const char* const kClasses[] = {"warrior", "cleric", "mage", "berserker", "sylph", "engineer"};
        if (std::none_of(std::begin(kClasses), std::end(kClasses), [&](const char* k) { return cls == k; })) return false;
        ChangePlayerClass(cls);
    }
    auto opts = RespawnOptions(player().team);
    for (size_t i = 0; i < opts.size(); ++i)
        if (opts[i]->tag == tag || tag.empty()) {
            player().respawnChoice = tag.empty() ? player().respawnChoice : i;
            sortieQueued_ = true;
            std::printf("sortie: %s as %s at %s (in %.1f s)\n", player().name.c_str(), player().cls.c_str(),
                        opts[player().respawnChoice]->tag.c_str(), double(player().respawnTimer.Seconds()));
            return true;
        }
    return false;
}

std::string Game::ResultJson() const {
    auto teamName = [](Team t) { return t == Team::White ? "White" : t == Team::Black ? "Black" : "None"; };
    std::string s = "{\"winner\": \"";
    s += drawn_ ? "draw" : teamName(winner_);
    s += "\", \"team\": \"";
    s += teamName(team_);
    s += "\", \"matchId\": \"" + matchId_ + "\", \"completed\": ";
    s += MatchOver() ? "true" : "false";
    s += ", \"fighters\": [";
    for (size_t i = 0; i < fighters_.size(); ++i) {
        const Fighter& f = *fighters_[i];
        std::string name;
        for (char c : f.name) name += c == '"' || c == '\\' ? '_' : c;
        char buf[420];
        const float next = f.level < 5 ? levelExp_[f.level + 1] : levelExp_[5];
        std::snprintf(buf, sizeof(buf),
                      "%s{\"name\": \"%s\", \"team\": \"%s\", \"class\": \"%s\", \"level\": %d, \"exp\": %.0f, "
                      "\"nextExp\": %.0f, \"kills\": %d, \"deaths\": %d, \"towers\": %d, \"player\": %s}",
                      i ? ", " : "", name.c_str(), teamName(f.team), f.cls.c_str(), f.level, f.exp, next, f.kills,
                      f.deaths, f.towersDestroyed, i == 0 ? "true" : "false");
        s += buf;
    }
    return s + "]}\n";
}

std::string Game::Describe() const {
    std::string s;
    char buf[200];
    for (const auto& m : monuments_) {
        std::snprintf(buf, sizeof(buf), "  %s %s #%d %s at (%.0f, %.0f, %.0f) rotY %.1f dir [%.0f, %.0f]\n",
                      m.castle ? "castle" : "tower ", m.tag.c_str(), m.number, TeamName(m.owner), m.pos.x, m.pos.y,
                      m.pos.z, m.rotY, m.dirMin, m.dirMax);
        s += buf;
    }
    for (const auto& g : gates_) {
        std::snprintf(buf, sizeof(buf), "  gate %s at (%.0f, %.0f, %.0f) hp %.0f%s\n", TeamName(g->team), g->pos.x, g->pos.y,
                      g->pos.z, g->hp, g->broken ? " broken" : "");
        s += buf;
    }
    s += "  respawn options:";
    for (const auto* m : RespawnOptions(team_))
        s += " " + (m->castle ? std::string("castle") : "tower" + std::to_string(m->number));
    return s + "\n";
}

std::string Game::CombatState() const {
    std::string s;
    char buf[200];
    for (const auto& f : fighters_) {
        const char* st = f->state == State::Alive ? "alive" : f->state == State::Dying ? "dying" : "dead";
        std::snprintf(buf, sizeof(buf), "  %s (%s) %s Lv%d hp %.1f/%.0f action %s at (%.0f, %.0f, %.0f)%s%s\n",
                      f->name.c_str(), TeamName(f->team), st, f->level, f->hp, f->stats.hpMax, f->act.Name().c_str(),
                      f->pos.x, f->pos.y, f->pos.z,
                      f->bot ? " goal " : "", f->bot ? f->goalName.c_str() : "");
        s += buf;
    }
    if (shots_) {
        std::snprintf(buf, sizeof(buf), "  projectiles fired %zu, hit %zu\n", shots_, shotHits_);
        s += buf;
    }
    return s;
}

bool Game::FighterAlive(size_t i) const { return i < fighters_.size() && fighters_[i]->state == State::Alive; }

void Game::DamageGimmicks(Fighter& a, const HitDef& hit, const XMFLOAT3& at) {
    if (a.bot && !a.botBreak) return;  // mission botDetail_ IsMonumentBreak false
    // Gimmick damage = GimmickAttackLvl x gimmickDamageRate_ (x CastleDamageRate on a castle monument,
    // x resistPhysics_ on a gate). Interpretation: docs/FIDELITY_LEDGER.md "Objectives".
    auto once = [&](const void* g) {
        if (std::find(a.struckGimmicks.begin(), a.struckGimmicks.end(), g) != a.struckGimmicks.end()) return false;
        a.struckGimmicks.push_back(g);
        return true;
    };
    // Built siege weapons of the other team (rams / ballistas / cannons): damage like a tower (gimmickAttack x
    // gimmickDamageRate_); at zero they collapse to their materials pile (GIMMICK_BUILD_NAUGHT) and can be rebuilt.
    // Ladders are not attackable here. INFERRED behaviour (the native siege damage path is not recovered).
    for (auto& sg : siege_) {
        if (!sg.built || sg.type == "Ladder" || sg.team == a.team || sg.team == Team::None || sg.hp <= 0) continue;
        if (std::hypot(at.x - sg.pos.x, at.z - sg.pos.z) > hit.radius + 250 || at.y < sg.pos.y - 200) continue;
        if (!once(&sg)) continue;
        sg.hp = std::max(0.0f, sg.hp - a.stats.gimmickAttack * hit.gimmickDamageRate);
        std::printf("gimmick hit: %s %s -> %s %s, hp %.0f/%.0f\n", a.name.c_str(), hit.name.c_str(), sg.type.c_str(),
                    sg.tag.c_str(), sg.hp, sg.hpMax);
        if (sg.hp > 0) continue;
        if (sg.rider >= 0 && size_t(sg.rider) < fighters_.size()) fighters_[size_t(sg.rider)]->riding = -1;
        sg.rider = -1, sg.built = false, sg.progress = 0;
        if (sg.meshBuilt != SIZE_MAX) renderer_->SetMeshVisible(sg.meshBuilt, false);
        if (sg.meshMaterials != SIZE_MAX) renderer_->SetMeshVisible(sg.meshMaterials, true);
        RebuildBuildables();
        std::printf("siege destroyed: %s %s by %s\n", sg.type.c_str(), sg.tag.c_str(), a.name.c_str());
    }
    for (auto& m : monuments_) {
        if (m.owner == Team::None || m.owner == a.team || m.hp <= 0) continue;
        if (m.castle && a.bot && !botDamageCastle_[a.team == Team::White ? 1 : 0]) continue;  // mission-disabled
        if (std::hypot(at.x - m.pos.x, at.z - m.pos.z) > hit.radius + m.radius || at.y < m.pos.y - 200) continue;
        if (!once(&m)) continue;
        const float damage = a.stats.gimmickAttack * hit.gimmickDamageRate * (m.castle ? a.stats.castleDamageRate : 1.0f);
        m.hp = std::max(0.0f, m.hp - damage);
        if (!m.castle && m.owner == team_ && m.hp > 0 && logThrottle_[&m] <= 0) {  // own tower: once per 10 s (INFERRED)
            Log(LogTemplate("TXHML00003", m.number));  // "Tower %d is under attack!"
            logThrottle_[&m] = 10;
        }
        std::printf("gimmick hit: %s %s -> %s %s %.1f damage, hp %.0f/%.0f\n", a.name.c_str(), hit.name.c_str(),
                    m.castle ? "castle" : "tower", m.tag.c_str(), damage, m.hp, m.buildPoint);
        if (m.hp > 0) continue;
        if (m.castle) {
            // mission scripts wait on the side's castle break (cam_TUTORIAL_01 mission02 win callback)
            PostMission(m.owner == Team::Black ? "MESSAGE_GAME_BREAK_BLACK_CASTLE_MONUMENT" : "MESSAGE_GAME_BREAK_WHITE_CASTLE_MONUMENT");
            GameSet(a.team, "castle monument destroyed");
        } else {
            std::printf("tower %d destroyed by %s\n", m.number, a.name.c_str());
            Log(LogTemplate("TXHML00004", m.number));  // "Tower %d has been destroyed!"
            FireMission("breakmonu", 0, m.tag);
            ++a.towersDestroyed;
            AddExp(a, "BreakMonument");
            m.owner = Team::None;
            m.progress = 0;
            RefreshMonumentVisibility();
        }
    }
    for (auto& g : gates_) {
        if (g->team == a.team || g->broken) continue;
        if (std::hypot(at.x - g->pos.x, at.z - g->pos.z) > hit.radius + g->radius || at.y < g->pos.y - 200) continue;
        if (!once(g.get())) continue;
        const float damage = a.stats.gimmickAttack * hit.gimmickDamageRate * g->resist;
        g->hp = std::max(0.0f, g->hp - damage);
        std::printf("gimmick hit: %s %s -> %s gate %.1f damage, hp %.0f/%.0f\n", a.name.c_str(), hit.name.c_str(),
                    TeamName(g->team), damage, g->hp, g->hpMax);
        if (const auto ev = expEvents_.find("DamageCastleGate"); ev != expEvents_.end() && ev->second.cond0 > 0) {
            a.gateDamage += damage;  // DamageCastleGate: OfflineExp per ConditionParam0 (500) damage
            const float chunks = std::floor(a.gateDamage / ev->second.cond0);
            a.gateDamage -= chunks * ev->second.cond0;
            AddExp(a, "DamageCastleGate", chunks);
        }
        if (g->hp > 0) continue;
        AddExp(a, "BreakCastleGate");
        g->broken = true;
        g->collision.Clear();
        renderer_->SetMeshVisible(g->mesh, false);
        if (g->brokenMesh != SIZE_MAX) renderer_->SetMeshVisible(g->brokenMesh, true);
        std::printf("%s gate broken by %s\n", TeamName(g->team), a.name.c_str());
        Log(strings_.Get(g->team == team_ ? "TXHML00013" : "TXHML00014"));  // under siege / attacking the enemy castle
        FireMission("gate", g->team == Team::White ? 1 : 0);  // POWER_COLOR of the gate's side
    }
}

void Game::GameSet(Team winner, const char* reason) {
    if (winner_ != Team::None) return;
    winner_ = winner;
    std::printf("game set: %s wins (%s)\n", TeamName(winner), reason);
    PostMission(winner == Team::White ? "MESSAGE_GAME_SET_WIN_WHITE" : "MESSAGE_GAME_SET_WIN_BLACK");
}

bool Game::EnemyGateBroken() const {
    for (const auto& g : gates_)
        if (g->team != team_ && g->broken) return true;
    return false;
}

bool Game::DebugPlaceForSiege(const std::string& target) {
    Fighter& p = player();
    const Monument* own = nullptr;
    for (const auto& m : monuments_)
        if (m.castle && m.owner == team_) own = &m;
    XMFLOAT3 at = {}, look = {};
    if (target == "castle") {
        const Monument* enemy = nullptr;
        for (const auto& m : monuments_)
            if (m.castle && m.owner != team_ && m.owner != Team::None) enemy = &m;
        if (!enemy) return false;
        look = enemy->pos;
        const float d = enemy->radius + 120;
        at = {enemy->pos.x + std::sin(enemy->rotY * kDeg) * d, enemy->pos.y, enemy->pos.z + std::cos(enemy->rotY * kDeg) * d};
    } else if (target == "own-castle") {  // repair tests: the own castle, damaged by 3000
        if (!own) return false;
        for (auto& m : monuments_)
            if (&m == own) m.hp = std::max(1.0f, m.hp - 3000);
        look = own->pos;
        const float d = own->radius + 120;
        at = {own->pos.x + std::sin(own->rotY * kDeg) * d, own->pos.y, own->pos.z + std::cos(own->rotY * kDeg) * d};
    } else if (target == "gate") {
        const Gate* gate = nullptr;
        for (const auto& g : gates_)
            if (g->team != team_) gate = g.get();
        if (!gate || !own) return false;
        look = gate->pos;
        const float dx = own->pos.x - gate->pos.x, dz = own->pos.z - gate->pos.z, l = std::hypot(dx, dz);
        at = {gate->pos.x + dx / l * 250, gate->pos.y, gate->pos.z + dz / l * 250};  // the outside (own castle) side
    } else {
        return false;
    }
    float y;
    if (collision_.GroundY(at.x, at.z, at.y + 600, y)) at.y = y;
    p.pos = at;
    p.heading = std::atan2(look.x - at.x, look.z - at.z);
    p.appearing = false;
    StartAction(p, "stand");
    std::printf("play: siege test at (%.0f, %.0f, %.0f) facing the enemy %s\n", at.x, at.y, at.z, target.c_str());
    return true;
}

void Game::UpdateProjectiles(float dt) {
    for (auto& p : projectiles_) {
        p.life -= dt;
        p.pos = {p.pos.x + p.vel.x * dt, p.pos.y + p.vel.y * dt, p.pos.z + p.vel.z * dt};
        Fighter& owner = *fighters_[p.owner];
        if (p.pierce) {
            float ground;
            if (collision_.GroundY(p.pos.x, p.pos.z, p.pos.y + 200, ground)) p.pos.y = ground;
            for (auto& r : p.rehit) r.second -= dt;
            std::erase_if(p.rehit, [](const auto& r) { return r.second <= 0; });
            const float period = p.hit->interval > 0 ? p.hit->interval / 30.0f : p.life + 1;
            for (auto& dp : fighters_) {
                Fighter& d = *dp;
                if (d.team == owner.team || d.state != State::Alive || d.appearing || !d.act.Damageable() ||
                    d.act.HitState() == "INVINCIBLE" ||
                    std::any_of(p.rehit.begin(), p.rehit.end(), [&](const auto& r) { return r.first == &d; }))
                    continue;
                const float dist = std::hypot(p.pos.x - d.pos.x, p.pos.z - d.pos.z);
                if (dist > p.hit->radius + kRadius || std::fabs(d.pos.y - p.pos.y) > 300) continue;
                p.rehit.push_back({&d, period});
                ApplyHit(owner, d, *p.hit, p.pos, std::max(0.0f, dist - kRadius));
            }
            continue;
        }
        bool hit = false;
        for (auto& dp : fighters_) {  // first enemy fighter inside radius_ (+ the movement capsule, ESTIMATE)
            Fighter& d = *dp;
            if (d.team == owner.team || d.state != State::Alive || d.appearing || !d.act.Damageable() ||
                d.act.HitState() == "INVINCIBLE")
                continue;
            const float cy = std::clamp(p.pos.y, d.pos.y, d.pos.y + kHeight);
            const float dist = std::sqrt((p.pos.x - d.pos.x) * (p.pos.x - d.pos.x) + (p.pos.y - cy) * (p.pos.y - cy) +
                                         (p.pos.z - d.pos.z) * (p.pos.z - d.pos.z));
            if (dist > p.hit->radius + kRadius) continue;
            ApplyHit(owner, d, *p.hit, p.pos, std::max(0.0f, dist - kRadius));
            hit = true;
            break;
        }
        if (!hit) {  // gimmicks (towers, castles, gates) through the melee path, with the bullet's own hit list
            std::swap(owner.struckGimmicks, p.struckGimmicks);
            DamageGimmicks(owner, *p.hit, p.pos);
            std::swap(owner.struckGimmicks, p.struckGimmicks);
            hit = !p.struckGimmicks.empty();
        }
        float ground;
        if (!hit && collision_.GroundY(p.pos.x, p.pos.z, p.pos.y + 50, ground) && ground > p.pos.y) hit = true;  // terrain
        if (hit) {
            ++shotHits_;
            p.life = 0;
            if (p.explode) Explode(owner, *p.explode, p.pos);
        }
    }
    std::erase_if(projectiles_, [](const Projectile& p) { return p.life <= 0; });
}

// Area hit at an impact point (siege shell explosion): every enemy fighter inside radius_ plus gimmicks, once.
void Game::Explode(Fighter& owner, const HitDef& hit, const XMFLOAT3& at) {
    for (auto& dp : fighters_) {
        Fighter& d = *dp;
        if (d.team == owner.team || d.state != State::Alive || d.appearing || d.act.HitState() == "INVINCIBLE") continue;
        const float cy = std::clamp(at.y, d.pos.y, d.pos.y + kHeight);
        const float dist =
            std::sqrt((at.x - d.pos.x) * (at.x - d.pos.x) + (at.y - cy) * (at.y - cy) + (at.z - d.pos.z) * (at.z - d.pos.z));
        if (dist > hit.radius + kRadius) continue;
        ApplyHit(owner, d, hit, at, std::max(0.0f, dist - kRadius));
    }
    std::vector<const void*> struck;
    std::swap(owner.struckGimmicks, struck);
    DamageGimmicks(owner, hit, at);
    std::swap(owner.struckGimmicks, struck);
    std::printf("explosion: %s %s at (%.0f, %.0f, %.0f)\n", owner.name.c_str(), hit.name.c_str(), at.x, at.y, at.z);
}

bool Game::DebugPlaceAtSiegeSite(const std::string& type) {
    for (const auto& sg : siege_) {
        if (sg.type != type || sg.built) continue;
        testSite_ = int(&sg - siege_.data());
        player().pos = {sg.pos.x, sg.pos.y + 5, sg.pos.z - 200};
        std::printf("siege: test at %s pile %s (buildPoint %.0f)\n", type.c_str(), sg.tag.c_str(), sg.buildPoint);
        return true;
    }
    return false;
}

bool Game::LadderEnds(const XMFLOAT3& around, XMFLOAT3& foot, XMFLOAT3& top) const {
    const Siege* s = nullptr;
    float best = 1e30f;
    for (const auto& sg : siege_)
        if (sg.type == "Ladder" && sg.built) {
            const float d = std::hypot(sg.pos.x - around.x, sg.pos.z - around.z);
            if (d < best) best = d, s = &sg;
        }
    if (!s) return false;
    const float fx = std::sin(s->yaw), fz = std::cos(s->yaw);
    float lowY = 1e9f, highY = -1e9f, lowT = 0, highT = 0;
    for (float t = -900; t <= 900; t += 50) {
        const float x = s->pos.x + fx * t, z = s->pos.z + fz * t;
        float a = -1e9f, b;
        if (collision_.GroundY(x, z, s->pos.y + 3000, b)) a = b;
        if (buildables_.GroundY(x, z, s->pos.y + 3000, b)) a = std::max(a, b);
        static int traced = 0;
        if (std::getenv("HW_TRACE_CLIMB") && traced < 37) ++traced, std::printf("ladder-profile %s: t %+5.0f y %.0f (yaw %.2f)\n", s->tag.c_str(), t, a, s->yaw);
        if (a < -1e8f) continue;
        if (a < lowY) lowY = a, lowT = t;
        if (a > highY) highY = a, highT = t;
    }
    if (lowY > 1e8f) return false;
    foot = {s->pos.x + fx * lowT, lowY, s->pos.z + fz * lowT};
    top = {s->pos.x + fx * highT, highY, s->pos.z + fz * highT};
    return true;
}

float Game::DebugClimbLadder(Camera& camera) {
    int lad = -1;
    for (size_t i = 0; i < siege_.size(); ++i)
        if (siege_[i].type == "Ladder" && siege_[i].built) lad = int(i);
    if (lad < 0) return -1;
    const Siege& s = siege_[lad];
    // Ground profile along the ladder's local z (both directions), from the stage plus buildables.
    const float fx = std::sin(s.yaw), fz = std::cos(s.yaw);
    float lowT = 0, highT = 0, lowY = 1e9f, highY = -1e9f;
    for (float t = -900; t <= 900; t += 50) {
        const float x = s.pos.x + fx * t, z = s.pos.z + fz * t;
        float a = -1e9f, b;
        if (collision_.GroundY(x, z, s.pos.y + 3000, b)) a = b;
        if (buildables_.GroundY(x, z, s.pos.y + 3000, b)) a = std::max(a, b);
        std::printf("ladder-profile: t %+5.0f y %.0f\n", t, a);
        if (a > -1e8f && a < lowY) lowY = a, lowT = t;
        if (a > highY) highY = a, highT = t;
    }
    Fighter& p = player();
    p.pos = {s.pos.x + fx * lowT, lowY, s.pos.z + fz * lowT};
    const float dir = highT > lowT ? 1.0f : -1.0f;
    float top = p.pos.y;
    for (int i = 0; i < 30 * 8; ++i) {
        PlayInput in;
        in.moveZ = 1;  // forward = (-sin yaw, cos yaw)
        camera.yaw = std::atan2(-fx * dir, fz * dir);
        Update(1.0f / 30, in, camera);
        top = std::max(top, p.pos.y);
        if (i % 30 == 0)
            std::printf("ladder-walk: t %+.0f side %+.0f y %.0f action %s\n",
                        (p.pos.x - s.pos.x) * fx + (p.pos.z - s.pos.z) * fz,
                        (p.pos.x - s.pos.x) * fz - (p.pos.z - s.pos.z) * fx, p.pos.y, p.act.Name().c_str());
    }
    std::printf("ladder-climb: %s from y %.0f reached y %.0f (profile top %.0f)\n", s.tag.c_str(), lowY, top, highY);
    return top - lowY;
}

bool Game::DebugRamAtGate() {
    const Gate* gate = nullptr;
    for (const auto& g : gates_)
        if (g->team != team_ && !g->broken) gate = g.get();
    int ram = -1;
    for (size_t i = 0; i < siege_.size(); ++i)
        if (siege_[i].type == "BatteringRam" && siege_[i].built) ram = int(i);
    if (!gate || ram < 0) return false;
    Fighter& p = player();
    // Stand 560 units from the gate on the side facing our castle, facing the gate (ram 200 ahead, slam at +300).
    const Monument* own = nullptr;
    for (const auto& m : monuments_)
        if (m.castle && m.owner == team_) own = &m;
    float dx = own ? own->pos.x - gate->pos.x : 1, dz = own ? own->pos.z - gate->pos.z : 0;
    const float l = std::max(1.0f, std::hypot(dx, dz));
    dx /= l, dz /= l;
    p.pos = {gate->pos.x + dx * 560, gate->pos.y - 75, gate->pos.z + dz * 560};
    float y;
    if (collision_.GroundY(p.pos.x, p.pos.z, p.pos.y + 300, y)) p.pos.y = y;
    p.heading = std::atan2(-dx, -dz);
    p.riding = ram;
    siege_[ram].rider = 0;
    std::printf("siege: test ram mounted %s before %s gate\n", siege_[ram].tag.c_str(), TeamName(gate->team));
    return true;
}

bool Game::DebugMountSiege(const std::string& type, float& cameraYaw) {
    const Monument* target = nullptr;
    for (const auto& m : monuments_)
        if (m.castle && m.owner != team_) target = &m;
    int best = -1;
    float bd = 1e30f;
    for (size_t i = 0; i < siege_.size(); ++i) {  // the built weapon of this type nearest the enemy castle
        if (siege_[i].type != type || !siege_[i].built || !target) continue;
        const float d = std::hypot(siege_[i].pos.x - target->pos.x, siege_[i].pos.z - target->pos.z);
        if (d < bd) bd = d, best = int(i);
    }
    if (best < 0) return false;
    Fighter& p = player();
    p.pos = {siege_[best].pos.x, siege_[best].pos.y + 5, siege_[best].pos.z - 150};
    p.riding = best;
    siege_[best].rider = 0;
    const float heading = std::atan2(target->pos.x - siege_[best].pos.x, target->pos.z - siege_[best].pos.z);
    cameraYaw = -heading;
    std::printf("siege: test mounted %s %s, %.0f from %s\n", type.c_str(), siege_[best].tag.c_str(), bd, target->tag.c_str());
    return true;
}

// Siege weapons (built Cannon / Ballista). E (gimGetOff) mounts the nearest one within reach and dismounts; while
// mounted the weapon turns with the camera and the attack button (gimShot) fires its shell:
//   Cannon:   H_catapult_ball (initialRate_ 4000, livingTime_ 4) exploding as H_catapult (radius_ 350)
//   Ballista: H_Ballista_Mv   (initialRate_ 4500, livingTime_ 4) exploding as H_Ballista_Ep (radius_ 220)
// PLACEHOLDERS: reach 300, reload 3 s / 1.5 s (prototype param0_..14_ are unlabelled), muzzle height 150,
// straight flight (the a_/b_ arc terms are unused), damage uses the rider's stats.
void Game::UpdateSiege(Fighter& f, const PlayInput& in, float camYaw, float dt) {
    for (auto& s : siege_) s.cooldown = std::max(0.0f, s.cooldown - dt);
    const int self = 0;  // only the player mounts siege weapons so far (fighters_[0])
    if (f.state != State::Alive) {
        if (f.riding >= 0) siege_[f.riding].rider = -1;
        f.riding = -1;
        return;
    }
    if (in.use) {
        if (f.riding >= 0) {
            siege_[f.riding].rider = -1;
            f.riding = -1;
            std::printf("siege: dismounted\n");
        } else {
            int best = -1;
            float bd = 300;
            for (size_t i = 0; i < siege_.size(); ++i) {
                const float d = std::hypot(siege_[i].pos.x - f.pos.x, siege_[i].pos.z - f.pos.z);
                if (siege_[i].built && siege_[i].type != "Ladder" && siege_[i].rider < 0 && d < bd) bd = d, best = int(i);
            }
            if (best >= 0) {
                f.riding = best;
                siege_[best].rider = self;
                std::printf("siege: mounted %s %s\n", siege_[best].type.c_str(), siege_[best].tag.c_str());
            }
        }
    }
    if (f.riding < 0) return;
    Siege& s = siege_[f.riding];
    if (s.type == "BatteringRam") {
        // The ram goes where its rider pushes it (PLACEHOLDER: 200 units ahead of the rider, 0.6x walk speed set in
        // Update) and slams H_battering_ram (center_ 0,0,300, radius_ 200, gimmickDamageRate_ 65) on attack.
        const float fx = std::sin(f.heading), fz = std::cos(f.heading);
        s.pos = {f.pos.x + fx * 200, f.pos.y, f.pos.z + fz * 200};
        s.yaw = f.heading;
        if (s.meshBuilt != SIZE_MAX)
            renderer_->SetMeshWorld(s.meshBuilt, XMMatrixRotationY(s.yaw) * XMMatrixTranslation(s.pos.x, s.pos.y, s.pos.z));
        if (!in.attack || s.cooldown > 0) return;
        if (const HitDef* ram = combat_.Hit("H_battering_ram")) {
            Explode(f, *ram, {s.pos.x + fx * ram->center.z, s.pos.y + 100, s.pos.z + fz * ram->center.z});
            s.cooldown = 2.0f;  // PLACEHOLDER swing time
            std::printf("siege: BatteringRam slam\n");
        }
        return;
    }
    s.yaw = camYaw;
    f.heading = camYaw;
    if (!in.attack || s.cooldown > 0) return;
    const bool cannon = s.type == "Cannon";
    const HitDef* shell = combat_.Hit(cannon ? "H_catapult_ball" : "H_Ballista_Mv");
    const HitDef* blast = combat_.Hit(cannon ? "H_catapult" : "H_Ballista_Ep");
    if (!shell) return;
    const float sx = std::sin(s.yaw), sz = std::cos(s.yaw);
    Projectile p;
    p.pos = {s.pos.x + sx * 120, s.pos.y + 150, s.pos.z + sz * 120};
    const float ce = std::cos(playerAimPitch_), se = std::sin(playerAimPitch_);  // mounted aim follows the camera
    p.vel = {sx * ce * shell->speed, se * shell->speed, sz * ce * shell->speed};
    p.life = shell->life;
    p.hit = shell;
    p.explode = blast;
    p.owner = 0;
    for (size_t i = 0; i < fighters_.size(); ++i)
        if (fighters_[i].get() == &f) p.owner = i;
    projectiles_.push_back(p);
    ++shots_;
    s.cooldown = cannon ? 3.0f : 1.5f;
    std::printf("siege: %s fired %s\n", s.type.c_str(), shell->name.c_str());
}

void Game::OnActionEvent(const Fighter& f, const ActionCommand& c) {
    if (c.cls == "command::MagicShot") {
        const HitDef* hit = combat_.Hit(c.text);
        if (!hit || !hit->bullet) {
            std::fprintf(stderr, "MagicShot %s: no JsonBulletParam\n", c.text.c_str());
            return;
        }
        // Spawn: trans_ in character space from about weapon height (ESTIMATE: the RightWeapon bone is not
        // sampled; 80 units up), flying along the heading at initialRate_ for livingTime_ (INFERRED units).
        const float s = std::sin(f.heading), co = std::cos(f.heading);
        Projectile p;
        p.pos = {f.pos.x + hit->trans.x * co + hit->trans.z * s, f.pos.y + 80 + hit->trans.y,
                 f.pos.z - hit->trans.x * s + hit->trans.z * co};
        p.vel = {s * hit->speed, 0, co * hit->speed};
        p.life = hit->life;
        p.hit = hit;
        for (size_t i = 0; i < fighters_.size(); ++i)
            if (fighters_[i].get() == &f) p.owner = i;
        projectiles_.push_back(p);
        ++shots_;
        return;
    }
    if (c.cls == "command::EffectReq" || c.cls == "command::Effect") {
        // EffectReq paramName_ -> PlayerEffectParam effectName_ / trans_ (character space) / scale_ / timeScale_;
        // Effect label_ directly (gimmick and some character actions). boneName_ is not followed yet (ESTIMATE:
        // the fighter's origin).
        std::string label = c.text;
        float tx = 0, ty = 10, tz = 0, scale = 1, timeScale = 1;
        if (c.cls == "command::EffectReq") {
            if (!effectsLoaded_) UpdateEffects(0);
            const Json& e = effectParam_[c.text];
            label = e["effectName_"].String();
            const auto& t = e["trans_"].Items();
            if (t.size() == 3) tx = float(t[0].Number()), ty = float(t[1].Number()), tz = float(t[2].Number());
            scale = float(e["scale_"].Number(1));
            timeScale = float(e["timeScale_"].Number(1));
        }
        if (label.empty()) return;
        if (c.cls == "command::EffectReq" && !effectParam_[c.text]["boneName_"].String().empty()) {
            // boneName_: placed on the bone; coordKind_ CONSTRAIN follows it (cast glows on the staff, E_enc_cst ...)
            const Json& e = effectParam_[c.text];
            size_t fi = 0;
            for (size_t i = 0; i < fighters_.size(); ++i)
                if (fighters_[i].get() == &f) fi = i;
            if (e["coordKind_"].String() == "CONSTRAIN") {
                SpawnAttachedEffect(c.text, fi, false, "");
            } else {
                SpawnEffect(label, BonePoint(f, e["boneName_"].String(), {tx, ty, tz}), f.heading, scale, timeScale);
            }
            return;
        }
        const float s = std::sin(f.heading), co = std::cos(f.heading);
        SpawnEffect(label, {f.pos.x + tx * co + tz * s, f.pos.y + ty, f.pos.z - tx * s + tz * co}, f.heading, scale,
                    timeScale);
        return;
    }
    // Sound commands in the action scripts name SE cues (seId_ -> SE%06d). Only fighters near the player are
    // heard (ESTIMATE: 3000 units; XACT distance attenuation is not modelled). Effects: NOT YET (docs/GFX_FORMAT.md).
    const bool se = c.cls == "command::PlayGameSe" || c.cls == "command::PlayGameAttackSe" || c.cls == "command::PlayGameFootSe";
    const bool voice = c.cls == "command::PlayGameVoice";
    if (!(se && c.value > 0) && !(voice && c.value >= 0)) return;
    const Fighter& p = player();
    if (&f != &p && std::hypot(f.pos.x - p.pos.x, f.pos.z - p.pos.z) > 3000) return;
    if (voice) {
        // INFERRED: Voice.xsb holds two parallel 15-cue sets, V1 0 xxxx and V1 1 xxxx, matching id_ 0..1400 (multiples
        // of 100); the set digit is taken as SexType (MALE 0, FEMALE 1). isLoop_ is not honoured yet.
        char cue[16];
        std::snprintf(cue, sizeof(cue), "V1%d%04d", f.male ? 0 : 1, int(c.value));
        PlayCue(cue);
        return;
    }
    char cue[16];
    std::snprintf(cue, sizeof(cue), "SE%06d", int(c.value));
    PlayCue(cue);
}

void Game::PlayCue(const std::string& cue) {
    ++cuesRequested_;
    lastCue_ = cue;
    if (audio_) audio_->PlayCue(cue);
}

}  // namespace hw

namespace hw {
void Game::ApplyCameraMode(Camera& camera, int mode) {
    if (mode < 0 || mode > 4) return;
    if (!cameraModesLoaded_) {  // data missing: the earlier distance steps (INFERRED) and the current pitch stay
        if (mode >= 1) camera.distance = mode == 1 ? 300.0f : mode == 2 ? 400.0f : mode == 3 ? 520.0f : 640.0f;
        return;
    }
    const CameraMode& m = cameraModes_[mode];
    camera.distance = m.distance;
    camera.lookAtHeight = m.lookAt;
    if (!camera.pitchFromArgs) camera.pitch = cameraBasePitch_ = m.pitch;
}
}  // namespace hw
