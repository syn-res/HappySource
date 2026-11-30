#include "game.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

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
        const int t = target == Const("SCR_REBIRTH_TARGET_WHITE") ? 1 : target == Const("SCR_REBIRTH_TARGET_BLACK") ? 2 : 0;
        const int k = type == Const("SCR_REBIRTH_TYPE_SPECIAL") ? 2 : type == Const("SCR_REBIRTH_TYPE_PENALTY") ? 1 : 0;
        g.rebirth_[t][k] = seconds;
        std::printf("mission: rebirth time target %d type %d = %g s\n", t, k, seconds);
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

// scr_SetRebirthTime: a value for the fighter's own team (or PLAYER, for the human) overrides the default.
// INFERRED precedence: SPECIAL, then PENALTY, then NORMAL; the WARS scripts only set SPECIAL (Black, 26 s).
float Game::RebirthTime(const Fighter& f) const { return RebirthTimeFor(f.team, f.bot); }

float Game::RebirthTimeFor(Team team, bool bot) const {
    const int targets[2] = {bot ? -1 : 0, int(team)};
    for (int k = 2; k >= 0; --k)
        for (int t : targets)
            if (t >= 0 && rebirth_[t][k] >= 0) return rebirth_[t][k];
    return normalRebirth_;
}

std::string Game::MissionInfo() const {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "mission running=%d result=%s kills W%d B%d rebirth W%.0f B%.0f",
                  mission_ && mission_->Running() ? 1 : 0, missionResult_.empty() ? "-" : missionResult_.c_str(),
                  kills_[int(Team::White)], kills_[int(Team::Black)],
                  RebirthTimeFor(Team::White, true), RebirthTimeFor(Team::Black, true));
    return buf;
}

void Game::Init(Renderer& renderer, const Bres& stage, const std::string& stageName,
                const std::filesystem::path& dataDir, const PlayOptions& options) {
    renderer_ = &renderer;
    team_ = options.team;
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
        // NormalRebirthTime 7 s, PenaltyRebirthTime 12, MenuRespawnRebirthTime 15 (only Normal is applied so far).
        const Json env = LoadJson(dataDir / "json" / "game" / "GameEnvironment.json")["JsonGameEnvironment"];
        const std::string seed = env["modeSetting_"][options.mode]["GameSeedSetting"].String();
        const Json& s = env["seedSetting_"][seed];
        if (seed.empty() || !s.IsObject()) throw std::runtime_error("GameEnvironment: no seed setting for " + options.mode);
        normalRebirth_ = float(s["NormalRebirthTime"].Number(kRebirthTime));
        botAttackFrequency_ = float(s["BotAttackFrequency"].Number(1));
        std::printf("play: mode %s, seed %s: NormalRebirthTime %.0f s\n", options.mode.c_str(), seed.c_str(), normalRebirth_);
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
        static const char* extra = std::getenv("HW_COLL_EXTRA");  // research: also the _dhit / _ehit sets
        if (extra && n.ends_with(".ccp") && n.find(extra) != std::string::npos) collision_.AddCcp(e.data);
        if (n == "navi000.spd") nav_.Load(e.data);
        if (n.ends_with(".gpt"))
            for (auto& p : ParseGpt(e.data)) stagePaths_.push_back(std::move(p));
    }
    if (!stagePaths_.empty()) std::printf("play: %zu stage paths (.gpt)\n", stagePaths_.size());
    collision_.Build();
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

    fighters_.push_back(BuildFighter(team_, false, dataDir, options.playerClass, &options.playerEquip));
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
    for (int i = 0; i < options.opponents; ++i) fighters_.push_back(BuildFighter(enemy, true, dataDir, options.botClass));
    for (int i = 0; i < options.allies; ++i) fighters_.push_back(BuildFighter(team_, true, dataDir, options.botClass));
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
    f.cursorMoved = false;
    f.cursor = AutoSpellTarget(f);
    f.sinceApUse = 0;
    f.cooldown[slot] = s->coolTime * f.buffs.coolRate;  // CoolTime buff (INFERRED: a recast factor)
    f.recast[s] = s->coolTime * f.buffs.coolRate;
    f.activeSkill = s;
    f.combo = 0;
    f.attackQueued = false;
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
        target->enchant = e->second;
        target->enchantKind = s.kind;
        target->enchantTime = enchantDuration_;
        // scr_SetPlayerBeginEnchantCallback (native event 14) filters by element type and waits for the player's own
        // status (Codex TUTORIAL_NATIVE_FOLLOWUP 12): delivered when the player itself becomes enchanted.
        if (target == &player()) FireMission("enchant", EnchantType(*target));
        std::printf("enchant: %s gives %s %s for %.0f s\n", f.name.c_str(), target->name.c_str(), e->second.c_str(),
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
        if (!dest || !SpawnPoint(*dest, at, yaw)) {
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
    float y;
    if (collision_.GroundY(at.x, at.z, at.y + 600, y)) at.y = y;
    std::printf("skill: %s casts %s at (%.0f, %.0f, %.0f)%s\n", f.name.c_str(), hit->name.c_str(), at.x, at.y, at.z,
                f.cursorMoved ? " (aimed)" : "");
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
    renderer_->SetMeshVisible(pilot.bodyMesh, false);
    for (const auto& p : pilot.parts) renderer_->SetMeshVisible(p.mesh, false);
    std::printf("robot: %s summons the Ultimate Weapon (HP %.0f, resist x%.2f physical / x%.2f magic)\n", pilot.name.c_str(),
                robot.hp, robot.resistPhysics, robot.resistMagic);
}

void Game::SpawnEffect(const std::string& label, XMFLOAT3 at, float yaw, float scale, float timeScale) {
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
    if (!it->second) return;
    playing_.emplace_back(*it->second, at, yaw, scale, timeScale, effectSeed_++ * 2654435761u);
    ++effectsSpawned_;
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
    lastSprites_ = sprites.size();
    renderer_->SetSprites(std::move(sprites));
}

void Game::ReleasePilot(Fighter& robot) {
    if (robot.pilot < 0) return;
    Fighter& p = *fighters_[robot.pilot];
    p.piloting = -1;
    p.appearing = false;
    p.pos = robot.pos;
    renderer_->SetMeshVisible(p.bodyMesh, true);
    for (const auto& part : p.parts) renderer_->SetMeshVisible(part.mesh, true);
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
    if (loop && f.skillHeld <= 0) {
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
                                                  const std::map<std::string, std::string>* equipOverride) {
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
        f->parts.push_back({renderer_->AddModel(m, tex), joint});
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
    std::vector<std::unique_ptr<DdsImage>> keep;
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
            std::string name = models[type]["modelName" + std::to_string(i) + "_"].String();
            Bres b = LoadBres(dataDir / "gimmick" / (name + ".bres"));
            const BresEntry* e = b.Find(name + ".rrm");
            if (!e) throw std::runtime_error("monument model missing: " + name);
            Model model = ParseRrm(e->data);
            m.radius = std::max(m.radius, 0.5f * std::max(model.boundsMax[0] - model.boundsMin[0],
                                                         model.boundsMax[2] - model.boundsMin[2]));
            m.mesh[i] = renderer_->AddModel(model, TexturesFor(model, b, keep));
            renderer_->SetMeshWorld(m.mesh[i], world);
        }
        // ASSUMPTION: a monument's durability is its buildPoint_ (castle 2700; a tower once built 1000).
        m.hp = m.castle || m.owner != Team::None ? m.buildPoint : 0;
        monuments_.push_back(m);
    }
    if (monuments_.empty()) throw std::runtime_error("stage gimmick table has no monuments");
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
        if (type == "Fish" || type == "Raft") {
            // Placed by a stage path, not by transX_ (the placements have none). Fish: the path named after the tag,
            // looped at param0_ units/s (INFERRED: 300 / 500, the only per-fish rate). Raft: glig_raftpath<param8_>,
            // then the path starting where it ends (number + 1 first: sligQ 01 -> 02 -> 03 -> 11 -> 12 -> 13).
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
                    auto joins = [&](size_t a, size_t b) {
                        const auto& e = stagePaths_[a].points.back();
                        const auto& s = stagePaths_[b].points.front();
                        return std::hypot(e.x - s.x, e.z - s.z) < 300;
                    };
                    while (mv->legs.size() < 16) {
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
                    // Per-leg pairs param0_/1_, 2_/3_, 4_/5_ (sligQ: three legs each way, three pairs). INFERRED: the
                    // first of a pair is the harbor wait in seconds; the boat speed is not recovered (ESTIMATE 600).
                    int pairs = 0;
                    while (pairs < 3 && g["param" + std::to_string(2 * pairs) + "_"].type() != Json::Type::Null) ++pairs;
                    for (size_t l : mv->legs) {
                        const int k = pairs ? ((number(l) % 10) - 1 + pairs) % pairs : 0;
                        mv->legWaits.push_back(float(g["param" + std::to_string(2 * k) + "_"].Number(20)));
                    }
                    mv->speed = 600;
                    mv->wait = mv->legWaits[0];
                    // param9_ 1 (sligA boat 2, sligQ boat 4, sharing a chain with another boat): starts half a
                    // chain later so the two are spread out (INFERRED).
                    if (g["param9_"].Number(0) == 1 && mv->legs.size() > 1) {
                        mv->leg = mv->legs.size() / 2;
                        mv->wait = mv->legWaits[mv->leg];
                    }
                    for (int i = 0; i < 3 && !collisionName.empty(); ++i) {
                        Bres* cb = container(p["modelName" + std::to_string(i) + "_"].String());
                        if (const BresEntry* ce = cb ? cb->Find(collisionName) : nullptr) {
                            mv->chit = ce->data;
                            break;
                        }
                    }
                    collisionName.clear();  // moves with the boat (mv->collision), not in the static stage set
                }
                PathPose(stagePaths_[mv->legs[mv->leg]], 0, mv->pos, mv->heading);
                std::string chain;
                for (size_t l : mv->legs) chain += (chain.empty() ? "" : " -> ") + stagePaths_[l].name;
                std::printf("  path mover %s %s on %s (%zu points%s), speed %.0f, at (%.0f, %.0f, %.0f)\n", type.c_str(),
                            tag.c_str(), chain.c_str(), stagePaths_[first].points.size(),
                            stagePaths_[first].loop ? ", loop" : "", mv->speed, mv->pos.x, mv->pos.y, mv->pos.z);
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
        } else {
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

void Game::UpdateGates(float dt) {
    // gimmick_castle_gate "open" is triggered by Trap areas around the gate; their size is not in the data.
    constexpr float kGateOpenRadius = 1200;  // ESTIMATE: an ally this close opens the gate
    for (auto& g : gates_) {
        if (g->broken) continue;
        bool ally = false;
        for (const auto& f : fighters_)
            ally |= f->team == g->team && f->state == State::Alive &&
                    std::hypot(f->pos.x - g->pos.x, f->pos.z - g->pos.z) < kGateOpenRadius;
        const float last = float(std::max(1u, g->clip.frames) - 1);
        float target = ally ? last : 0.0f;
        float next = g->frame + std::clamp(target - g->frame, -dt * 30.0f, dt * 30.0f);
        if (next == g->frame && g->lift >= 0) continue;
        g->frame = next;
        std::vector<float> pos, nrm;
        std::vector<XMFLOAT4X4> joints;
        g->skin->Pose(&g->clip, std::min(g->frame, last - 0.001f), pos, nrm, &joints);
        renderer_->UpdateVertices(g->mesh, pos, nrm);
        const float lift = joints.empty() ? 0.0f : joints[0]._42;  // null1 translation (model space)
        if (std::fabs(lift - g->lift) > 1) {  // move the door collision with the door
            g->lift = lift;
            g->collision.Clear();
            g->collision.AddCcp(g->chit, XMMatrixTranslation(0, lift, 0) * XMLoadFloat4x4(&g->world));
            g->collision.Build();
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

bool Game::SpawnPoint(const Monument& m, XMFLOAT3& pos, float& yawDeg) const {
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
    if (!SpawnPoint(m, f.pos, yaw)) {
        // Special-mode maps (scolA, sdemA, sspcA) place their castles off the map; their spawns are
        // scripted. Until the Squirrel VM runs those scripts, use open ground near the centre.
        if (!collision_.FindSpawn(0, 0, 40000, f.pos)) throw std::runtime_error("no walkable spawn point");
        std::printf("play: %s has no ground nearby (special-mode map); centre fallback spawn\n", m.tag.c_str());
        f.lastSpawnTag += " (fallback)";
    }
    f.heading = yaw * kDeg;
    if (&f == &player() && forceRespawn_) f.pos = forceRespawnPos_, f.heading = forceRespawnYaw_ * kDeg;  // scr_PlayerSetForceRespawnPosition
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
    f.attackQueued = false;
    f.building = false;
    f.blown = false;
    f.knock = {};
    f.vel = {};
    f.fallTop = -1e9f;  // a fall counts from where the new body starts falling
    f.flash = 0;
    StartAction(f, "appear_respawn");
    renderer_->SetMeshVisible(f.bodyMesh, true);
    for (const auto& p : f.parts) renderer_->SetMeshVisible(p.mesh, true);
}

void Game::Die(Fighter& f) {
    if (&f == &player()) PostMission("MESSAGE_PLAYER_DEAD");
    if (f.state != State::Dying) {  // not a defeat (a fall, ...): TXHML00002 "... died from a suicidal act!"
        f.respawnTimer = RebirthTime(f);
        std::wstring line = strings_.Get("TXHML00002");
        if (const size_t at = line.find(L"[Player1GamerTag]"); at != std::wstring::npos) line.replace(at, 17, LogName(f));
        Log(line);
        f.lastKiller.clear();
    }
    f.state = State::Dead;
    f.building = false;
    renderer_->SetMeshVisible(f.bodyMesh, false);
    for (const auto& p : f.parts) renderer_->SetMeshVisible(p.mesh, false);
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
    camera.follow = true;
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
                camera.distance = next == 1 ? 300.0f : next == 2 ? 400.0f : next == 3 ? 520.0f : 640.0f;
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
    pi.guard = in.guard;
    playerAimYaw_ = -camera.yaw;
    // The default orbit pitch (0.35, camera above looking down) aims level; tilting the view down aims lower.
    playerAimPitch_ = 0.35f - camera.pitch;
    if (in.guard && player().actions->Find("fire_ball_start"))  // shooting aims along the camera (INFERRED)
        pi.face = true, pi.faceYaw = -camera.yaw;  // camera forward (-sin yaw, cos yaw) as atan2(x, z)
    pi.gimmick = in.gimmick;
    pi.skill = in.skill;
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
    UpdateEffects(dt);
    for (auto& f : fighters_)
        if (f->state != State::Dead && f->piloting < 0 && !(f->robot && f->pilot < 0)) PoseFighter(*f);

    if (player().state != State::Dead) {
        const Fighter& view = player().piloting >= 0 ? *fighters_[player().piloting] : player();
        camera.target[0] = view.pos.x;
        camera.target[1] = view.pos.y + (view.robot ? 300 : 70);
        camera.target[2] = view.pos.z;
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
    f.respawnTimer -= dt;
    XMFLOAT3 at;
    float yaw;
    if (camera && !opts.empty() && SpawnPoint(*opts[f.respawnChoice], at, yaw)) {  // show where the player will appear
        camera->target[0] = at.x;
        camera->target[1] = at.y + 70;
        camera->target[2] = at.z;
    }
    const bool held = camera && holdRespawn_ && !sortieQueued_;  // the select screen has not sent the player out yet
    // botDetail_ IsRespawn false (scr_BotPlayerSetRespawnEnable): the bot stays down until the script spawns it.
    if (f.respawnTimer <= 0 && !opts.empty() && !held && (!f.bot || (f.respawnEnabled && !f.awaitingSortie))) {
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
        f.respawnTimer -= dt;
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
    f.skillHeld = in.skill ? 0.6f : std::max(0.0f, f.skillHeld - dt);
    if (f.activeSkill) UpdateSkillChain(f);
    // While a mage shot is held, skill A is the max-shot trigger (RT + A), not the A skill.
    const bool maxShotCombo = in.skill == 1 && in.guard && IsShot(f.act.Name());
    if (in.skill && !maxShotCombo && !f.activeSkill && !f.appearing && !IsReaction(f.act.Name())) UseSkill(f, in.skill - 1);

    // Action selection: attacks chain through attackN / guard_attackN at AttackWait; reactions, appear and
    // guard transitions run to their end; otherwise guard, build, run or stand from the intent.
    const std::string name = f.act.Name();
    const bool moving = in.moveX * in.moveX + in.moveZ * in.moveZ > 0.01f;
    if (in.attack) f.attackQueued = true;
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
        if (f.attackQueued && f.act.ChainReady()) {
            const std::string next = (StartsWith(name, "guard_attack") ? "guard_attack" : "attack") + std::to_string(f.combo + 1);
            const Action* a = f.actions->Find(next);
            bool hasHit = false;  // chains stop where the hit table ends (no H_attack_07/08 for the warrior)
            if (a)
                for (const auto& c : a->commands) hasHit |= c.op == ActionCommand::Op::Hit && combat_.Hit(c.text);
            f.attackQueued = false;
            // Enchanted (mage/sylph Enchant skills): the sixth swing becomes enc_<element>_attack (player_common;
            // its Wrr00Attack6 motion is the warrior's sixth attack). INFERRED.
            if (f.enchantTime > 0 && f.combo + 1 == 6 && !StartsWith(name, "guard_attack") &&
                f.actions->Find(f.enchant)) {
                StartAction(f, f.enchant);
                ++f.combo;
            } else if (hasHit) {
                StartAction(f, next);
                ++f.combo;
            }
        }
    } else if (IsAttack(name) && !IsShot(name) && f.combo) {
        f.swings = f.combo;  // chain over
        f.combo = 0;
        f.attackQueued = false;
    }
    const std::string current = f.act.Name();
    const bool busy = (IsAttack(current) && !f.act.Finished()) || reacting || appearing || transition || f.activeSkill;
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
        if (shooter && in.guard && !f.building) {
            f.shotFamily = ShotFamilyOf(f.enchantTime > 0 ? f.enchantKind : "");
            StartAction(f, f.shotFamily + "_start");  // the shot fires after the start animation
            f.attackQueued = false;
        } else if (f.attackQueued) {
            StartAction(f, in.guard && !shooter ? "guard_attack1" : "attack1");
            f.combo = 1;
            f.attackQueued = false;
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
    if (f.aiming && f.activeSkill && now == f.activeSkill->castLoop) {
        // The stick moves the spell cursor instead of the caster (PLACEHOLDER speed and reach: the Capture skill's
        // captureCursorSpeed_ 750 / captureCursorDistLimit_ 1850, the only cursor values in PlayerBasicParam).
        if (!f.cursorMoved) f.cursor = AutoSpellTarget(f);
        if (moving) {
            f.cursorMoved = true;
            f.cursor.x += in.moveX * captureCursorSpeed_ * dt;
            f.cursor.z += in.moveZ * captureCursorSpeed_ * dt;
            const float dx = f.cursor.x - f.pos.x, dz = f.cursor.z - f.pos.z, d = std::hypot(dx, dz);
            if (d > captureCursorDistLimit_)
                f.cursor.x = f.pos.x + dx / d * captureCursorDistLimit_, f.cursor.z = f.pos.z + dz / d * captureCursorDistLimit_;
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
    next = collision_.Slide(next, kRadius, kStepHeight, kHeight);
    const XMFLOAT3 afterStage = next;
    if (!matchStarted_) next = barriers_.Slide(next, kRadius, kStepHeight, kHeight);  // start barriers
    for (const auto& g : gates_) next = g->collision.Slide(next, kRadius, kStepHeight, kHeight);  // closed doors
    for (const auto& m : movers_)
        if (!m->chit.empty()) next = m->collision.Slide(next, kRadius, kStepHeight, kHeight);  // raft hulls
    const XMFLOAT3 afterGates = next;
    next = buildables_.Slide(next, kRadius, kStepHeight, kHeight);
    if (&f == &player() && std::getenv("HW_TRACE_SLIDE")) {  // research: which collision set moves the player
        auto moved = [](const XMFLOAT3& a, const XMFLOAT3& b) { return std::hypot(a.x - b.x, a.z - b.z); };
        if (moved(want, next) > 20)
            std::printf("slide: at (%.0f,%.0f,%.0f) stage %.0f gates/barriers %.0f buildables %.0f\n", f.pos.x, f.pos.y,
                        f.pos.z, moved(want, afterStage), moved(afterStage, afterGates), moved(afterGates, next));
    }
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
                f.respawnTimer = RebirthTime(f);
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
                if (d < tb) tb = d, tower = &m, buildTower = true;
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
                f.thinkTimer = 0;
                f.sidestep = 0.6f;
            }
            f.progressPos = f.pos;
            f.stuckTimer = 0;
        }
        if (f.thinkTimer <= 0 || std::hypot(goal.x - f.pathGoal.x, goal.z - f.pathGoal.z) > 300) {
            f.path = nav_.Path(f.pos, goal);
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
        if (f.sidestep > 0) {  // perpendicular nudge around corners
            f.sidestep -= dt;
            std::swap(gx, gz);
            gx = -gx;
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
    d.sinceDamage = 0;
    std::printf("hit: %s %s %s -> %s %.2f damage (%s%s), hp %.1f/%.0f\n", a.name.c_str(), a.act.Name().c_str(),
                hit.name.c_str(), d.name.c_str(), damage, back ? "back" : "front", guarded ? ", guarded" : "", d.hp,
                d.stats.hpMax);
    d.combo = 0;
    d.attackQueued = false;
    d.building = false;
    if (d.hp <= 0) {
        d.state = State::Dying;
        d.stateTime = 0;
        d.respawnTimer = RebirthTime(d);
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
                             (hit.stumbleRadius <= 0 && hit.stumbleRate > 0);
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
            const float rate = hit.stumbleRate > 0 ? hit.stumbleRate : hit.blowRate;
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
    for (const auto& p : f.parts) {
        renderer_->SetMeshWorld(p.mesh, f.skinner->Attach(p.joint, f.joints[p.joint]) * world);
        renderer_->SetMeshTint(p.mesh, tint);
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

std::wstring Game::CenterText() const {
    const Fighter& p = player();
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
    s += L"\n" + std::to_wstring(int(std::ceil(std::max(p.respawnTimer, 0.0f)))) + L"   [1-9 / Tab select]";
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
    s.respawnTimer = std::max(0.0f, p.respawnTimer);
    s.seconds = int(std::ceil(std::max(matchTime_, 0.0f)));
    s.murderer = p.lastKiller, s.cls = p.cls;
    return s;
}

void Game::ChangePlayerClass(const std::string& cls) {
    Fighter& old = player();
    renderer_->SetMeshVisible(old.bodyMesh, false);
    for (const auto& part : old.parts) renderer_->SetMeshVisible(part.mesh, false);
    const int savedLevel = playerLevel_;
    playerLevel_ = old.level;
    auto nf = BuildFighter(old.team, false, dataDir_, cls, nullptr);  // the class's starting equipment (loadouts are per class: open)
    playerLevel_ = savedLevel;
    nf->name = old.name, nf->kills = old.kills, nf->deaths = old.deaths, nf->towersDestroyed = old.towersDestroyed;
    nf->exp = old.exp, nf->lastSpawnTag = old.lastSpawnTag, nf->lastKiller = old.lastKiller;
    nf->state = State::Dead, nf->respawnTimer = old.respawnTimer, nf->respawnChoice = old.respawnChoice;
    renderer_->SetMeshVisible(nf->bodyMesh, false);
    for (const auto& part : nf->parts) renderer_->SetMeshVisible(part.mesh, false);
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
    renderer_->SetMeshVisible(old.bodyMesh, false);
    for (const auto& part : old.parts) renderer_->SetMeshVisible(part.mesh, false);
    const int savedLevel = playerLevel_;
    playerLevel_ = old.level;
    auto nf = BuildFighter(old.team, false, dataDir_, cls, &equip);
    playerLevel_ = savedLevel;
    nf->name = old.name, nf->pos = old.pos, nf->heading = old.heading, nf->state = old.state, nf->kills = old.kills;
    nf->deaths = old.deaths, nf->exp = old.exp, nf->lastSpawnTag = old.lastSpawnTag;
    const bool visible = old.state != State::Dead;
    renderer_->SetMeshVisible(nf->bodyMesh, visible);
    for (const auto& part : nf->parts) renderer_->SetMeshVisible(part.mesh, visible);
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
                        opts[player().respawnChoice]->tag.c_str(), std::max(0.0f, player().respawnTimer));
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
    s += "\", \"fighters\": [";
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
