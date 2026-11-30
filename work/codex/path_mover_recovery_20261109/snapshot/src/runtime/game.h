// S2 playable slice: warriors on a stage with the base game's castle/tower spawn rules and melee combat.
// Sources for every rule and value: docs/GAMEPLAY_RESEARCH.md and docs/FIDELITY_LEDGER.md.
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "action.h"
#include "audio.h"
#include "anim.h"
#include "collision.h"
#include "combat.h"
#include "gfx.h"
#include "json.h"
#include "navmesh.h"
#include "renderer.h"
#include "script.h"
#include "strings.h"
#include "ui.h"

namespace hw {

enum class Team { None, White, Black };

struct PlayInput {
    float moveX = 0, moveZ = 0;  // camera-relative stick, each in [-1, 1]
    bool attack = false;         // pressed: KeyboardCustomize "attack" = 256 (left mouse button)
    bool guard = false;          // held: "shot" = 32 (Space); the warrior's shot trigger guards (inferred)
    bool gimmick = false;        // held: build or destroy a tower (default key E, KeyboardCustomize "gimmick")
    int selectRespawn = -1;      // respawn menu: pick option index (keys 1-9)
    int skill = 0;               // pressed: 1 = skillA (key 1, 49), 2 = skillB (key 2, 50), 3 = teamSkill (key 3, 51)
    int selectSkill = 0;         // pressed: 1..9 = A1..A3, B1..B3, team 1..3 (skillA_1.. skillY_3: numpad 1-9 keys)
    bool cycleRespawn = false;   // respawn menu: next option (Tab)
    bool debugDie = false;       // debug only (K): no such control in the original
    bool debugLevelUp = false;   // debug only (tests): EXP to the next level threshold, through the normal level-up
    bool use = false;            // pressed: mount/dismount a siege weapon (KeyboardCustomize gimGetOff = 69, E)
    int cameraZoom = 0;          // pressed: +1 closer / -1 farther (camUp / camDown, mouse wheel): the camera angle type
    bool voiceMacro = false;     // pressed: open the voice macro window (voiceMacro, V)
    int vocalize = 0;            // pressed while the window is open: 1..4 = voiceMacro_up / left / right / down (F1-F4)
    bool skillSelectMode = false;  // held: skill change mode (skillChange, Shift)
};

struct PlayOptions {
    Team team = Team::White;     // the tutorial's player side
    std::vector<int> ownTowers;  // debug: towers (by number) owned by the player's team at start
    float startCountdown = 5;    // sq_test_game_config.nut GameStartCountDown default (seconds)
    int opponents = 1;           // enemy warriors (runtime bot; starts at the enemy castle)
    int allies = 0;              // bot warriors on the player's team
    // Classes (PlayerJobParam): warrior, berserker, mage, cleric, engineer, sylph. Actions from player_<class>.json.
    std::string playerClass = "warrior";
    std::string botClass = "warrior";
    std::vector<std::string> playerSkills;  // PlayerSkillParam names put into their button's slot (else pat000)
    // Player loadout (save profile / Dress-Up): slot (weapon, shield, head, body) -> ItemSeedParam id, replacing the
    // starting set's item when valid for the class (Game::ValidEquip). Accessory slots are stored but not applied.
    std::map<std::string, std::string> playerEquip;
    // Options (save profile settings): per-bank audio gains, linear 0..1.
    float bgmGain = 1, seGain = 1, voiceGain = 1;
    float opponentNear = -1;     // tests: place the first opponent this far in front of the player
    bool passiveOpponents = false;  // tests: opponents stand still
    int level = 1;               // player's PlayerJobParam level (Lvl1..)
    bool audio = false;          // XAudio2 playback (interactive runs); cue requests are counted either way
    // Campaign mission script run alongside the match (relative to Data/); empty disables it. No stage->campaign
    // mapping exists in the data; cam_WARS_Forest is the generic versus script (18/39 WARS scripts identical).
    std::string mission = "campaign/default/cam_WARS_Forest.bres";
    std::string mode = "Mode_Wars";  // GameEnvironment modeSetting_ key (offline versus against bots)
    std::string skillPattern;        // SkillObtainingPattern record (e.g. pat000); empty = rate_-weighted pick
    std::string difficulty;          // GameEnvironment difficulty_ key (NORMAL, HARD, COM_NORMAL...); empty = none
};

// PlayerSkillParam skillParam_ entry.
struct SkillDef {
    std::string name, kind, button;  // e.g. "Smash", "SKILL_W_SMASH", "A"
    float costAP = 0, weakCostAP = 0, coolTime = 0;
    std::string castBegin, castLoop, castEnd;  // isCast_ skills
    std::string action;  // non-cast skills: action name (INFERRED mapping from kind_), empty if unknown
};

class Game {
public:
    Game();
    ~Game();  // out of line: MissionHost is incomplete here
    // stage is the stage BRES (collision, navmesh, stage_setting.nut); stageName its stem (e.g. "sligB").
    void Init(Renderer& renderer, const Bres& stage, const std::string& stageName,
              const std::filesystem::path& dataDir, const PlayOptions& options);
    void Update(float dt, const PlayInput& input, Camera& camera);
    std::wstring Status() const;
    std::wstring CenterText() const;  // respawn menu; empty while alive
    const DirectX::XMFLOAT3& Position() const { return player().pos; }
    bool OnGround() const { return player().onGround; }
    bool Alive() const { return player().state != State::Dead; }
    bool MatchStarted() const { return matchStarted_; }
    const NavMesh& Nav() const { return nav_; }
    std::string Describe() const;  // monuments and respawn options, for logs and tests
    // Match result for the result screen (UI_menu2/result.sgfx): winner, the player's team and every fighter's
    // name, team, level, kills, deaths and towers destroyed. JSON.
    std::string ResultJson() const;
    // Minimap markers for minimap_<stage>.dds. INFERRED mapping: 64 world units per pixel of the 1024 image, centred
    // on the origin, +x right, +z down (fits both sligB castles to within a few pixels).
    std::vector<Ui::MapMarker> MapMarkers() const;
    std::string CombatState() const;  // HP and actions of every fighter, for logs and tests
    bool DebugPlaceAtTower(int number);  // tests: stand beside a tower regardless of owner
    bool DebugPlaceOpponent(float distance);  // tests: put opponent 1 in front of the player, facing it
    float Hp(size_t fighter) const { return fighter < fighters_.size() ? fighters_[fighter]->hp : 0; }
    size_t FighterCount() const { return fighters_.size(); }
    bool FighterAlive(size_t fighter) const;
    bool MatchOver() const { return winner_ != Team::None || drawn_; }
    size_t CuesRequested() const { return cuesRequested_; }
    bool EnemyGateBroken() const;
    // tests: stand in front of the enemy castle monument ("castle") or outside the enemy gate ("gate"), facing it
    bool DebugPlaceForSiege(const std::string& target);
    std::string MissionInfo() const;
    bool DebugMountSiege(const std::string& type, float& cameraYaw);
    bool DebugPlaceAtSiegeSite(const std::string& type);  // tests: stand at an unbuilt materials pile
    bool BuildingSiege() const { return player().buildSite >= 0; }
    bool TestSiteBuilt() const { return testSite_ >= 0 && siege_[testSite_].built; }  // DebugPlaceAtSiegeSite's pile
    bool DebugRamAtGate();  // tests: mount a built ram in front of the enemy gate
    void DebugWound(float hp, float ap) {  // tests: as if just hit and having just spent AP
        player().hp = hp, player().ap = ap, player().sinceDamage = 0, player().sinceApUse = 0;
    }
    void DebugLift(float h) { player().pos.y += h, player().onGround = false, player().fallTop = player().pos.y; }
    void DebugEnchant(const std::string& action) { player().enchant = action, player().enchantTime = enchantDuration_; }
    void DebugSpawnRobot() { SpawnRobot(player()); }
    float PlayerHp() const { return player().hp; }
    float PlayerAp() const { return player().ap; }
    std::string PlayerAction() const {  // action name + chain state, for test logs
        const Fighter& f = player();
        return f.act.Name() + (f.act.Finished() ? " finished" : "") + (f.activeSkill ? " skill " + f.activeSkill->kind : "") +
               (f.shotFamily.empty() ? "" : " shot " + f.shotFamily);
    }
    // What the original HUD reads each frame (docs/HUD_NATIVE_CONTRACT.md snapshot BEAEA0): raw current / maximum HP
    // and AP in stat units, level, total EXP and the cumulative level thresholds, the match clock in whole seconds.
    struct HudSnapshot {
        float hp = 0, hpMax = 0, ap = 0, apMax = 0, exp = 0;
        int level = 1, seconds = 0;
        bool alive = true;
        float levelExp[6] = {};  // Level1..Level5 cumulative EXP (index = level)
        // Learned skills per category (0 A, 1 B, 2 team), up to three each: the record name ("Smash") and the HUD
        // readiness input (63B4B0: 1 - remaining/coolTime, 1 when coolTime is 0; forced to 0 when AP < costAP_ or
        // dead, the 632E29 display gate with the raw table cost: the effective-cost multipliers are open).
        std::string skill[3][3];
        float ready[3][3] = {};
        int selected[3] = {};
    };
    HudSnapshot Hud() const;
    // Defeats in order (the kill log's events): killer and victim names and whether each is on the White team.
    struct Defeat {
        std::string killer;
        bool killerWhite = true;
        std::string victim;
        bool victimWhite = true;
    };
    const std::vector<Defeat>& Defeats() const { return defeats_; }
    // The HUD message log (HUD.MessageLogSet): every event line so far, markup included (UTF-16), oldest first.
    const std::vector<std::wstring>& LogLines() const { return log_; }
    // Tutorial / campaign mission presentation, requested by the mission script (game_mission.cpp).
    const std::string& MissionDialog() const { return dialogDoc_; }  // dialogDocs.json id while open, else ""
    void CloseMissionDialog() { dialogDoc_.clear(); }
    const std::string& MissionExplainText() const { return explainText_; }  // "#TXCMA..." banner, or ""
    float MissionFade() const { return fade_; }                      // 0 clear .. 1 black
    int MissionKeyHelp() const { return keyHelp_; }                  // SCR_KEY_HELP_* shown, -1 none
    int MissionConstant(const char* name) const;
    bool MissionPaused() const { return paused_; }
    bool MissionInputDisabled(int input) const { return (inputDisabled_ >> input) & 1; }  // SCR_INPUT_* bit
    const std::string& MissionResult() const { return missionResult_; }
    // Test autopilot support: the nearest living enemy fighter's position (false if none).
    bool NearestEnemy(DirectX::XMFLOAT3& pos) const;
    // The stage collision's highest floor under (x, z) (asset authoring checks: --probe-ground).
    bool StageGroundAt(float x, float z, float& y) const { return collision_.GroundY(x, z, 100000.0f, y); }
    bool NearestAlly(DirectX::XMFLOAT3& pos) const;  // the nearest living teammate of the player (test autopilot)
    // The mission's current objective beacon (the last "Ccam02*" scene effect not yet removed) and the nearest unbuilt
    // tower; both false when none.
    bool MissionBeacon(DirectX::XMFLOAT3& pos) const { pos = beaconPos_; return beaconId_ >= 0; }
    bool NearestUnbuiltTower(DirectX::XMFLOAT3& pos) const;
    bool NearestEnemySiege(DirectX::XMFLOAT3& pos) const;  // a built siege weapon of the other team
    // The nearest Ballista / Cannon site the player may use (not the other team's): where, and whether built.
    bool NearestOwnSiege(DirectX::XMFLOAT3& pos, bool& built) const;
    bool NearestSiegeOfType(const char* type, DirectX::XMFLOAT3& pos, bool& built,  // Ladder, BatteringRam...
                            const std::vector<DirectX::XMFLOAT3>* skip = nullptr) const;  // except these sites
    bool EnemyGateNear(const DirectX::XMFLOAT3& at, float r) const;  // an unbroken gate of the other team
    bool NearestEnemyGate(DirectX::XMFLOAT3& pos) const;               // the player's nearest such gate
    // The built ladder nearest `around`: its low and high ends along its local z (ground profile, as DebugClimbLadder).
    bool LadderEnds(const DirectX::XMFLOAT3& around, DirectX::XMFLOAT3& foot, DirectX::XMFLOAT3& top) const;
    bool PlayerRiding() const { return player().riding >= 0; }
    DirectX::XMFLOAT3 PlayerPosition() const { return player().pos; }
    // Respawn / class select (UI_Select, docs/NATIVE_UI_REQUESTS_1_5.md section 5) on live match data.
    struct SelectSnapshot {
        struct Chara {
            std::string name, cls;
            bool friendly = true, alive = true, bot = true, self = false;
            int level = 1, kills = 0, deaths = 0;
            float u = 0.5f, v = 0.5f;  // minimap position, 0..1 (MapMarkers' mapping)
        };
        struct Building {
            std::string tag;
            bool castle = false;
            int team = 2;  // 0 the player's team, 1 the other team, 2 nobody
            int number = 0;
            float u = 0.5f, v = 0.5f;
        };
        std::vector<Chara> charas;  // the player first
        std::vector<Building> buildings;
        float respawnTimer = 0;
        int seconds = 0;
        std::string murderer, cls;
    };
    SelectSnapshot Select() const;
    // Codex A39070 (HUD_GAPS_RECOVERY): a stat's level delta from its level-1 value min and the level 10 / 15 / 30 /
    // 50 anchors (LvUp_Max, MaxBreak_01..03), rounded half away from zero.
    static int ItemLevelDelta(int level, float min, float l10, float l15, float l30, float l50);
    // Codex A3CC40 / F076F0 / F07710: the seeded base roll min + (xorshift & 0x7FFF) % (max - min) (min if max <= min).
    static int ItemStatRoll(uint32_t seed, int min, int max);
    // HUD display events (scr_HUDOpenGameBattleStart: code 4 -> descriptor 6, TXEVM00010; Codex 6E77D0 / BBB730).
    std::vector<int> TakeHudEvents() { return std::exchange(hudEvents_, {}); }
    // Stage .gpt paths (docs/STAGE_FORMAT.md): polylines resampled every `spacing` units, the last segment
    // `lastSegment` long; `loop` paths end where they start (fish), open ones join end-to-start (raft legs).
    struct StagePath {
        std::string name;
        bool loop = false;
        float spacing = 100, lastSegment = 0;
        std::vector<DirectX::XMFLOAT3> points;
    };
    // .gpt: u32 count, count x 52-byte records {char name[20]; u8 ?[12]; u32 points; u32 loop; u32 offset;
    // f32 spacing; f32 lastSegment}, then the float3 points at each record's offset. Throws on a malformed file.
    static std::vector<StagePath> ParseGpt(const Bytes& data);
    struct MoverState { std::string tag, type, path; DirectX::XMFLOAT3 pos; float heading; bool waiting; };
    std::vector<MoverState> Movers() const;
    bool DebugPlaceOnMover(size_t i);  // tests: drop the player onto mover i
    void QueueHudEvent(int code) { hudEvents_.push_back(code); }  // tests (--hud-event); scripts use the native
    std::string PlayerClass() const { return fighters_.empty() ? std::string() : fighters_[0]->cls; }
    std::string PlayerEnchant() const {  // the SKILL_M_ENCHANT_* on the player, "" when none
        return fighters_.empty() || fighters_[0]->enchantTime <= 0 ? std::string() : fighters_[0]->enchantKind;
    }
    // The minimap view's centre: the viewed fighter's position as 0..1 of the minimap image (MapMarkers' mapping).
    std::pair<float, float> MinimapCentre() const;
    float PlayerHeading() const { return player().heading; }
    // Tower states by tower number for the HUD's tower strip: 0 unbuilt, 1 the player's team, 2 the other team.
    std::vector<int> TowerStates() const;
    // Minimap icons with the HUD's mapI_* symbols: castles (crown, blue = the player's team), built towers, allies /
    // enemies alive, and the player (mapI_me, drawn last). Positions 0..1 of the minimap image.
    struct MapIconInfo {
        std::string symbol;
        float u = 0, v = 0;
        bool castle = false;
    };
    std::vector<MapIconInfo> MapIcons() const;
    bool PlayerDead() const { return player().state == State::Dead; }
    // While held, the dead player does not respawn by itself (the select screen decides; bots are unaffected).
    void HoldPlayerRespawn(bool hold) { holdRespawn_ = hold; }
    // The select screen's sortie: class (rebuilt if it differs, level / EXP / scores kept) and respawn point (a
    // monument tag of the player's team); the player respawns once the timer has run out. False if refused.
    bool SortiePlayer(const std::string& cls, const std::string& tag);
    // The select screen's class preview (the native's renderModel): a posed model of `cls` in its starting
    // equipment and the player's team colours, rendered alone into an image. Cached per class.
    DdsImage ClassPreview(const std::string& cls, uint32_t w, uint32_t h);
    // Menus without a match (Dress-Up): only the data tables (strings, combat, skills, level-up, motion clips) - no
    // stage - so BuildFighter / posing / RenderMeshes work for previews.
    void InitPreview(Renderer& renderer, const std::filesystem::path& dataDir);
    // A class in a given loadout (slot -> catalog item id), standing, rendered alone (ClassPreview framing). Built
    // fighters are cached per loadout: the renderer cannot remove meshes, so each new loadout adds one hidden set.
    DdsImage LoadoutPreview(const std::string& cls, const std::map<std::string, std::string>& equip, uint32_t w, uint32_t h);
    bool PlayerWhite() const { return team_ == Team::White; }
    float DebugClimbLadder(Camera& camera);  // tests: walk up a built ladder; returns height gained  // tests: mount the weapon nearest the enemy castle  // mission script state, rebirth times and result, for logs and tests

private:
    struct MissionHost;
    friend struct MissionHost;
    struct Monument {
        std::string tag;
        bool castle = false;
        int number = 0;        // tower number (FieldMonument param0_)
        Team owner = Team::None;
        DirectX::XMFLOAT3 pos = {};
        float rotY = 0;                // degrees
        float dirMin = 0, dirMax = 0;  // param1_/param2_: respawn direction range, degrees (inferred)
        size_t mesh[2] = {};           // team models: [0] Black (model "A"), [1] White (model "B") (inferred)
        float progress = 0;            // build or destroy progress, in ConstructSpeed units
        float buildPoint = 1000;       // GimmickModelParam prototypes_ <type> buildPoint_
        float hp = 0;                  // durability: castles start at buildPoint_, towers get it when built
        float radius = 0;              // hit cylinder from the model bounds (ESTIMATE)
        float buildTime = 1;           // prototypes_ buildTime_ (progress per second = ConstructSpeed x buildTime_, inferred)
    };
    struct Part {
        size_t mesh;
        int joint;
    };
    enum class State { Alive, Dying, Dead };
    struct Intent {  // what a fighter wants this frame, from the keyboard or the bot
        float moveX = 0, moveZ = 0;  // world-space direction, length <= 1
        bool attack = false, guard = false, gimmick = false;
        int skill = 0;  // 1 = skillA, 2 = skillB, 3 = teamSkill
        bool face = false;  // turn to faceYaw (bots facing their target)
        float faceYaw = 0;
    };
    struct Fighter {
        std::string name;
        Team team = Team::White;
        bool bot = false;
        bool male = true;  // profile SexType (selects the voice set)
        std::string cls = "warrior";
        const ActionSet* actions = nullptr;  // player_common.json + player_<cls>.json
        float ap = 0;
        const SkillDef* skill[3] = {};  // slots A, B, T (team skill): the selected learned skill of each category
        float cooldown[3] = {};         // the selected skill's remaining recast (mirrors recast[skill[i]])
        // Learned skills per category (A, B, team; at most 3 each) and the chosen SkillObtainingPattern
        // (docs/NATIVE_UI_REQUESTS_1_5.md section 1: 63D1C0 ordered learning, 692460 initial attempts).
        std::vector<const SkillDef*> learned[3];
        int selected[3] = {};
        std::vector<std::string> pattern;   // skill1_..skill9_ kinds in learning order
        std::map<const SkillDef*, float> recast;  // remaining recast per skill (native: per skill ID)
        float skillHeld = 0;  // > 0 while the skill key was pressed recently (keeps skill loops running)
        float faintTimer = 0;  // remaining faint (stun) time
        int riding = -1;  // siege_ index while mounted
        int buildSite = -1;  // siege_ index being built from its materials pile
        DirectX::XMFLOAT3 knock = {};  // stumble push velocity while in reel_*, horizontal flight in blownoff
        bool blown = false;            // in blownoff / super_blownoff until landing
        float airTime = 0, apex = 0;   // blownoff flight log
        float fallTop = 0;             // highest y since leaving the ground (fall damage)
        std::string enchant;           // enc_<element>_attack while enchantTime > 0
        float enchantTime = 0;
        std::string enchantKind;       // the SKILL_M_ENCHANT_* that gave it ("" none): bot GetEnchant, shot family
        std::string shotFamily;        // the mage shot in progress: fire_ball / lightning_bolt / wind_blast / ice_shot
        float furyTime = 0, superGuardTime = 0, rushTime = 0;  // timed skill effects
        DirectX::XMFLOAT3 rushFrom = {};
        float repairLog = 0;  // repair message throttle
        float spinTime = 0;   // time in double_spinning_lv*
        float reelTimer = 0;  // remaining reel (stumble) time
        float rocketTime = 0, rocketBase = 0;  // Rocketman flight
        bool aiming = false, cursorMoved = false;  // area-spell cursor
        bool robot = false;    // the engineer's Ultimate Weapon (gimmick_robot)
        int pilot = -1;        // robot: fighters_ index of its pilot
        int piloting = -1;     // pilot: fighters_ index of the robot
        float resistPhysics = 1, resistMagic = 1;  // damage taken multipliers (robot prototypes_ resist*)
        DirectX::XMFLOAT3 cursor = {};
        float itemAttack = 0, itemMagicAttack = 0, itemDefense = 0, itemMagicDefense = 0;  // equipment levels
        float itemGuard = 0, itemGuardMagic = 0;  // shield ShieldGuardDamegeCoef / ShieldGuardMagicCoef
        DirectX::XMFLOAT3 blowFrom = {};
        const SkillDef* activeSkill = nullptr;  // running skill action chain
        int kills = 0, deaths = 0, towersDestroyed = 0;  // result scoreboard (TXMRT00009/10/11)
        int level = 1;          // in-match level (PlayerJobParam Lvl1..Lvl5)
        float exp = 0;          // PlayerLevelUpParam OfflineExp gained
        float gateDamage = 0;   // DamageCastleGate: exp per ConditionParam0 damage
        ClassStats stats;
        float hp = 80;
        size_t bodyMesh = 0;
        std::unique_ptr<Skinner> skinner;
        std::vector<Part> parts;
        ActionRunner act;
        State state = State::Alive;
        float stateTime = 0, respawnTimer = 0, sinceDamage = 0, flash = 0, sinceApUse = 0;
        size_t respawnChoice = 0;
        std::string lastSpawnTag;
        std::string lastKiller;  // who defeated this fighter last (the death screen's murderer)
        long long scriptId = -1;   // mission script bot id (scr_BotPlayerRegistAndCreate)
        bool scriptHold = false;   // the mission script holds this bot (no AI): Stay behaviour / ActionTrigger(false)
        bool lifeRecover = true, respawnEnabled = true, mapIconVisible = true;
        long long defendTrap = -1;  // SCR_ACTION_MODE_DEFENSE: hold the area of this mission trap (-1 = free)
        bool defendHome = false;    // botDetail_ BEHAVIOR_DEFENSE: hold the point it last appeared at (home)
        float defendRadius = 1500;  // botDetail_ BehaviorParamF (Deffence_stay_na 100, Deffence_near 500)
        bool tracking = false;      // botDetail_ BEHAVIOR_TRACKING: keeps with the player
        bool awaitingSortie = false;  // a registered mission bot not yet sent out (scr_BotPlayerSpawnTo*)
        DirectX::XMFLOAT3 home{};
        // Equipment buffs (BuffSeedParam), summed: additive stat fields, then multipliers (Game::ApplyGear).
        struct BuffTotals {
            float hpMax = 0, apMax = 0, attack = 0, defense = 0, magicAttack = 0, magicDefense = 0, guard = 0;
            float guardMagic = 0, construct = 0, gimmickAttack = 0, hpRecover = 0, apRecover = 0, moveRate = 0;
            float vs[3] = {1, 1, 1};          // VsWarrior / VsCleric / VsMage: damage dealt to that family
            float physDef = 0, magicDef = 0;  // Physical / MagicDamageDefRate: damage taken x (1 - rate)
            float coolRate = 1;               // CoolTime: recast x this
            float useAp = 1, teamUseAp = 1;   // UseAp / TeamUseAp: skill AP cost factors (Codex 62C000 fold)
        } buffs;
        bool botAttack = true, botSkill = true, botBreak = true;  // mission botDetail_ IsAttack / IsSkillAttack / IsMonumentBreak
        DirectX::XMFLOAT3 pos = {}, vel = {};
        float heading = 0;  // radians
        bool onGround = false, building = false, appearing = false;
        // Combat: combo chain and the targets struck by the current hit volume.
        int combo = 0;
        bool attackQueued = false;
        int lastHitSerial = -1;
        std::vector<const Fighter*> struck;
        std::vector<const void*> struckGimmicks;
        // Bot.
        float thinkTimer = 0, guardTimer = 0, decideTimer = 0;
        bool willAttack = false;
        int swings = 0;
        std::vector<DirectX::XMFLOAT3> path;
        size_t pathIndex = 0;
        DirectX::XMFLOAT3 pathGoal = {}, progressPos = {};
        float stuckTimer = 0, sidestep = 0;
        std::string goalName;  // current bot goal, for logs and tests
        std::vector<float> skinPos, skinNrm;
        std::vector<DirectX::XMFLOAT4X4> joints;
    };
    struct Gate {  // castle gate: skinned door lifted by its _000_open clip (gimmick_castle_gate "open")
        Team team = Team::None;
        size_t mesh = 0;
        std::unique_ptr<Skinner> skin;
        Clip clip;
        float frame = 0, lift = -1;
        DirectX::XMFLOAT4X4 world;
        DirectX::XMFLOAT3 pos;
        Bytes chit;            // ggat01_chit.ccp, moved with the door
        float hp = 15000, hpMax = 15000, resist = 0.4f;  // prototypes_ CastleGate hp_, resistPhysics_
        float radius = 400;    // hit cylinder from the model bounds (ESTIMATE)
        bool broken = false;
        size_t brokenMesh = SIZE_MAX;  // modelName1_ (ggat01b)
        CollisionWorld collision;
    };
    // A gimmick driven along stage paths: Fish swim their own loop (path named after the gimmick tag), Raft boats ride
    // their glig_raftpathNN chain between harbors with a moving collision that carries whoever stands on it.
    struct PathMover {
        std::string tag, type;
        size_t mesh = 0;
        std::vector<size_t> legs;     // stagePaths_ indices, ridden in order then repeated
        std::vector<float> legWaits;  // seconds waited before each leg (rafts at the harbor)
        size_t leg = 0;
        float s = 0, speed = 0, wait = 0;
        DirectX::XMFLOAT3 pos{};
        float heading = 0;
        Bytes chit;                   // gligAboat_Chit.ccp, moved with the boat
        CollisionWorld collision;
    };
    Fighter& player() { return *fighters_[0]; }
    const Fighter& player() const { return *fighters_[0]; }
    void UpdateGates(float dt);
    void UpdateMovers(float dt);
    const StagePath* FindPath(const std::string& name, size_t* index = nullptr) const;
    static void PathPose(const StagePath& p, float s, DirectX::XMFLOAT3& pos, float& heading);
    static float PathLength(const StagePath& p);

    void LoadMonuments(const std::string& stageName, const std::filesystem::path& dataDir);
    void LoadStartBarriers(const std::string& stageName, const std::filesystem::path& dataDir);
    void LoadStageGimmicks(const Bres& stage, const std::string& stageName, const std::filesystem::path& dataDir);
public:
    // "" when item `id` fits `slot` for class `cls` (dataKey "DataID_<team>_<sex>" also needs a model; "" skips it).
    static std::string EquipError(const Json& items, const std::string& cls, const std::string& slot,
                                  const std::string& id, const std::string& dataKey);
    static bool PartAvailable(const std::filesystem::path& dataDir, const std::string& partId);
    static std::string ItemModelsError(const std::filesystem::path& dataDir, const Json& item);

private:
    std::unique_ptr<Fighter> BuildFighter(Team team, bool bot, const std::filesystem::path& dataDir,
                                          const std::string& cls,
                                          const std::map<std::string, std::string>* equipOverride = nullptr);
    const ActionSet& ClassActions(const std::string& cls);
    void StartMatch();
    void RefreshMonumentVisibility();
    std::vector<const Monument*> RespawnOptions(Team team) const;
    bool SpawnPoint(const Monument& m, DirectX::XMFLOAT3& pos, float& yawDeg) const;
    void Spawn(Fighter& f, const Monument& m);
    void Die(Fighter& f);
    float RebirthTime(const Fighter& f) const;  // mission scr_SetRebirthTime, else the RebirthTimer default
    float RebirthTimeFor(Team team, bool bot) const;
    void PostMission(const char* message);       // MESSAGE_* to the mission script's callbacks
    void StartAction(Fighter& f, const std::string& name);
    const Clip* FindClipByName(const std::string& name) const;
    void UpdateFighter(Fighter& f, const Intent& in, float dt);
    void UpdateDead(Fighter& f, const PlayInput& in, float dt, Camera* camera);
    Intent BotIntent(Fighter& f, float dt);
    void ResolveHits(Fighter& attacker);
    void ResolveHit(Fighter& attacker, const HitDef& hit);
    // at: hit centre; dist: from it to the defender's capsule surface (selects blow / stumble zones).
    void ApplyHit(Fighter& attacker, Fighter& defender, const HitDef& hit, const DirectX::XMFLOAT3& at, float dist);
    void DamageGimmicks(Fighter& attacker, const HitDef& hit, const DirectX::XMFLOAT3& at);
    void GameSet(Team winner, const char* reason);
    void OnActionEvent(const Fighter& f, const ActionCommand& c);
    void PlayCue(const std::string& cue);
    void PoseFighter(Fighter& f);
    Monument* NearestTower(const DirectX::XMFLOAT3& pos, float maxDist);

    Renderer* renderer_ = nullptr;
    CollisionWorld collision_;
    CollisionWorld barriers_;          // start KeepOut/KeepOutChit collision until the match starts
    std::vector<size_t> barrierMeshes_;
    std::vector<std::unique_ptr<Gate>> gates_;
    std::vector<StagePath> stagePaths_;               // every .gpt record of the stage
    std::vector<std::unique_ptr<PathMover>> movers_;  // Fish / Raft gimmicks on those paths
    bool matchStarted_ = false;
    float countdown_ = 5;
    NavMesh nav_;
    StringTable strings_;
    Team team_ = Team::White;
    std::vector<Monument> monuments_;
    std::vector<std::unique_ptr<Fighter>> fighters_;  // [0] is the player
    bool passiveBots_ = false;
    int playerLevel_ = 1;
    Team winner_ = Team::None;
    bool drawn_ = false;
    float matchTime_ = 900;  // gemini_stage_table.json <stage> PlayTime (s)
    int bgmId_ = 0;          // gemini_stage_table.json <stage> BgmId -> cue BGM%05d
    std::unique_ptr<Audio> audio_;
    size_t cuesRequested_ = 0;
    std::string lastCue_;

    std::map<std::string, Clip> clips_;  // motion/player.bres + tplayer.bres, by clip name without .rra
    std::map<std::string, ActionSet> actionSets_;  // by class
    std::map<std::string, SkillDef> skills_;        // PlayerSkillParam, by kind_
    void LoadSkills(const std::filesystem::path& dataDir);
    void LoadLevelUp(const std::filesystem::path& dataDir);
    void AddExp(Fighter& f, const std::string& event, float times = 1);  // PlayerLevelUpParam event key
    bool LearnNext(Fighter& f);       // 63D1C0: the first unowned pattern skill whose category has < 3
    void SelectSkill(Fighter& f, int category, int index);  // sets skill[] / cooldown[] from learned + recast
    struct ExpEvent {
        float exp = 0, cond0 = 0, cond1 = 0;  // OfflineExp, ConditionParam0/1
    };
    std::map<std::string, ExpEvent> expEvents_;
    float levelExp_[6] = {};  // Level1..Level5 cumulative experience (index = level)
    bool UseSkill(Fighter& f, int slot);           // AP, cooldown and the skill's actions
    bool FireShot(Fighter& f, bool strong);        // the mage shot of f.shotFamily: AP, action, script events
    // Element type of an active enchant (Codex 3FBB10: 1 none, 2 Fire, 3 Lightning, 4 Wind = ENCHANT_WIND, 5 Ice).
    static int EnchantType(const Fighter& f);
    float EffectiveCost(const Fighter& f, const SkillDef& s) const;  // 693950: affordability, AP spent, HUD
    void UpdateSkillChain(Fighter& f);             // cast begin -> loop -> end
    void CastAreaSkill(Fighter& f, const SkillDef& s);  // area spell hit at cast end
    void SpawnRobot(Fighter& pilot);
    // Effects (gfx.h): ef_<label>.gfx from Data/effect/basic_effect.bres, PlayerEffectParam for EffectReq.
    void SpawnEffect(const std::string& label, DirectX::XMFLOAT3 at, float yaw, float scale = 1, float timeScale = 1);
    void UpdateEffects(float dt);
    std::map<std::string, std::unique_ptr<GfxEffect>> effects_;  // parsed on first use (nullptr = missing)
    std::vector<GfxInstance> playing_;
    Bres effectBres_;
    bool effectsLoaded_ = false;
    Json effectParam_;
    uint32_t effectSeed_ = 1;
    size_t effectsSpawned_ = 0;
public:
    size_t EffectsSpawned() const { return effectsSpawned_; }
    size_t EffectSprites() const { return lastSprites_; }
    void DebugEffect(const std::string& label) { SpawnEffect(label, player().pos, player().heading); }
private:
    size_t lastSprites_ = 0;
    void ReleasePilot(Fighter& robot);
    ActionSet robotActions_;
    bool robotLoaded_ = false;
    Bres robotBres_;
    DirectX::XMFLOAT3 AutoSpellTarget(const Fighter& f) const;
    static ClassStats WithItems(ClassStats s, const Fighter& f);  // job stats + equipment levels
    std::filesystem::path dataDir_;
    CombatTables combat_;
    StageSetting setting_;  // stage_setting.nut result (settingID 0)
    struct Projectile {  // MagicShot bullet (JsonBulletParam); not drawn (effects need .gfx semantics)
        DirectX::XMFLOAT3 pos, vel;
        float life = 0;
        const HitDef* hit = nullptr;
        size_t owner = 0;  // fighters_ index
        std::vector<const void*> struckGimmicks;
        const HitDef* explode = nullptr;  // siege shells: area hit at impact (H_catapult, H_Ballista_Ep)
        bool pierce = false;              // travelling area hit (sylph Cyclone): follows the ground, hits
        std::vector<std::pair<const void*, float>> rehit;  // every enemy in reach once per interval_
    };
    struct Siege {  // built Cannon / Ballista placement the player can mount (gimmick_cannon/ballista)
        std::string type, tag;
        DirectX::XMFLOAT3 pos;
        float yaw = 0;           // radians
        float cooldown = 0;
        int rider = -1;          // fighters_ index
        bool built = true;
        float progress = 0, buildPoint = 0;  // GimmickModelParam prototypes_ <type> buildPoint_
        float hp = 0, hpMax = 0;   // durability once built: prototypes_ hp_ (else buildPoint_, INFERRED)
        Team team = Team::None;    // tag prefix W / B (Wgbal01_002: White) - INFERRED from the stage tags
        size_t meshBuilt = SIZE_MAX, meshMaterials = SIZE_MAX;  // modelName0_ / modelName2_ (materials pile)
        Bytes chitMaterials, chitBuilt;  // collisionName0_ (chit#0) / collisionName1_ (chit#1)
        DirectX::XMFLOAT4X4 world{};
    };
    std::vector<Siege> siege_;  // also Ladder (built, not mounted)
    int testSite_ = -1;
    CollisionWorld buildables_;  // pile or built collision of each siege_ entry (rams excluded once built: they move)
    void RebuildBuildables();
    void UpdateSiege(Fighter& f, const PlayInput& in, float camYaw, float dt);
    void Explode(Fighter& owner, const HitDef& hit, const DirectX::XMFLOAT3& at);
    std::vector<Projectile> projectiles_;
    size_t shots_ = 0, shotHits_ = 0;
    void UpdateProjectiles(float dt);
    std::unique_ptr<MissionHost> missionHost_;
    std::unique_ptr<MissionScript> mission_;
    std::string missionResult_;
    // scr_SetRebirthTime values by [target PLAYER/WHITE/BLACK][type NORMAL/PENALTY/SPECIAL]; < 0 = not set.
    float rebirth_[3][3] = {{-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}};
    int kills_[3] = {};                         // defeats scored, by Team
    float normalRebirth_ = 7;                   // GameEnvironment seedSetting_ NormalRebirthTime
    float botAttackFrequency_ = 1;              // GameEnvironment seedSetting_ BotAttackFrequency
    std::mt19937 rng_{20090327};                // fixed seed: reproducible bot decisions
    std::string skillPattern_;                  // PlayOptions::skillPattern
    std::vector<Defeat> defeats_;
    std::vector<std::wstring> log_;                  // LogLines
    std::vector<int> hudEvents_;                     // queued HUD display events (view 0)
    std::map<const void*, float> logThrottle_;       // per-subject "under attack" / approach repeat timers
    bool logFive_ = false, logOne_ = false;          // time warnings sent
    void Log(const std::wstring& line);
    std::wstring LogName(const Fighter& f) const;    // name with the 716780 colour rule
    std::wstring LogTemplate(const char* key, int a = 0, int b = 0) const;  // %d substituted in order
    void UpdateLog(float dt);
    bool holdRespawn_ = false;
    bool sortieQueued_ = false;
    bool cameraBehindPending_ = false;
    // Mission script state (game_mission.cpp).
    struct Trap {
        long long id = 0;
        bool sphere = false;
        DirectX::XMFLOAT3 c = {};
        float sx = 0, sy = 0, sz = 0, rotDeg = 0, r = 0;  // box: full sizes, Y rotation; sphere: radius
    };
    std::vector<Trap> traps_;
    std::set<long long> trapsInside_;
    std::map<long long, size_t> botIds_;      // scr_BotPlayerRegistAndCreate id -> fighters_ index
    std::string dialogDoc_, explainText_;
    float fade_ = 0, fadeTarget_ = 0, fadeSpeed_ = 0;
    bool paused_ = false, countdownStopped_ = false, sallyPosted_ = false;
    int inputDisabled_ = 0;
    bool forceRespawn_ = false;
    DirectX::XMFLOAT3 forceRespawnPos_ = {};
    float forceRespawnYaw_ = 0;
    bool expEnabled_ = true, playerLearnOnLevel_ = true, botLearnOnLevel_ = true;
    int cameraAngle_ = -1;  // ANGLE_ZOOM_* (UP 0 is valid, 4F57C0); -1 = not set by the script / player yet
    float camRotFrom_ = 0, camRotTurned_ = 0;
    bool camRotActive_ = false;
    std::set<int> disabledLogs_;              // SCR_MESSAGE_LOG_* turned off by the script
    std::set<int> disabledBanners_;
    int playerSkillUses_ = 0;
    int playerHeals_ = 0;  // heals the player gave this match (scr_GetRecordTotalHealCount)
    long long beaconId_ = -1;
    int keyHelp_ = -1;
    DirectX::XMFLOAT3 beaconPos_ = {};
    bool voiceWindow_ = false, skillSelectMode_ = false;
    int lastVoice_ = -1;
    float teamChargeLeft_ = -1;  // the player's team skill in progress (MESSAGE_PLAYER_END_TEAM_CHARGE when it ends)
    Json missionJson_;                        // the campaign's CM:mission.json (profiles, bot behaviour, skill sets)
public:
    bool MissionNative(const std::string& name, const std::vector<ScriptValue>& a, ScriptValue& ret, std::string& error);
private:
    void MissionFrame(float dt, Camera& camera);
    void FireMission(const std::string& kind, long long param = 0, const std::string& tag = {});
    static std::string SkillKindById(int id);
    static int SkillIdByKind(const std::string& kind);
    std::map<std::string, std::unique_ptr<Fighter>> previews_;  // ClassPreview models (hidden, posed off-stage)
    std::map<std::string, std::unique_ptr<Fighter>> loadoutPreviews_;  // LoadoutPreview models by loadout key
    void ChangePlayerClass(const std::string& cls);
    void ApplyPlayerProfile(const std::string& cls, const std::map<std::string, std::string>& equip);
    // Item levels and buffs onto a built fighter: per slot (item id, level, buff ids).
    struct GearPiece {
        std::string item;
        int level = 1;
        std::vector<std::string> buffs;
        bool seeded = false;      // an owned instance's stat-roll seed (item +28); mission profiles have none
        uint32_t seed = 0;
    };
    void ApplyGear(Fighter& f, const std::vector<GearPiece>& gear);
    std::vector<GearPiece> ProfileGear(const std::string& profile) const;  // the mission profile's itemDetail_ entries
    // difficulty_ <Team>NormalDamageRate / <Team>UseAPRate by Team (INFERRED: damage received, AP cost factor)
    float damageTaken_[3] = {1, 1, 1}, apUse_[3] = {1, 1, 1};
    bool botMarchCastle_[2] = {true, true};     // scr_BotPlayerSetMarchCastleMonument, by POWER_COLOR (BLACK 0, WHITE 1)
    bool botDamageCastle_[2] = {true, true};    // scr_BotPlayerSetEnableDamageCastleMonument

    // Loaded from Data/json/player/PlayerBasicParam.json "normal".
    float turnSpeed_ = 880, attackTurnSpeed_ = 750, fallDieY_ = -7000, fallDistance_ = 125;
    float fallDamageDistance_ = 1010, fallDamageDistanceMax_ = 6200, fallDamageHp_ = 20, fallDamageHpMax_ = 200;
    float attackSpeedRate_ = 0.5f, guardSpeedRate_ = 0.45f, damageColorTime_ = 0.15f;
    float damageSpeedRate_ = 0.52f, backDamageSpeedRate_ = 0.47f, damageRotRate_ = 0.8f, backDamageRotRate_ = 0.75f;
    float enchantDuration_ = 30, enchantSelectionRadius_ = 3000;
    float playerAimYaw_ = 0;  // the camera's forward as a heading (atan2(x, z)): the player's target cursor
    float playerAimPitch_ = 0;  // elevation the camera aims at (radians, + up): siege shells (INFERRED)
    float furyDuration_ = 7, furyDamageAttackLvl_ = 600, furyHpRecover_ = 9, furyApRecover_ = 3.2f;
    float superGuardDuration_ = 24, superGuardLvl_ = 500;
    float rushSpeed_ = 1600, rushTurnSpeed_ = 265, rushDuration_ = 4.5f;
    float repairSpeed_ = 400, doubleSpinningSpeed_ = 465, doubleSpinningChangeTime_ = 1.5f;
    float rocketmanSpeed_ = 2800, rocketmanTurnSpeed_ = 235, rocketmanTime_ = 1, rocketmanTakeoffSpd_ = 1980;
    float rocketmanHeight_ = 280, rocketmanAntigravity_ = 1.5f, chargeAttackSpeedRate_ = 0.4f;
    float captureCursorSpeed_ = 750, captureCursorDistLimit_ = 1850, healSelectionRadius_ = 3000;
    float faintTime_ = 2;  // PlayerBasicParam faintTime_ (stun length)
    float reelSpeed_ = 600;  // PlayerBasicParam reelSpeed_
    DirectX::XMFLOAT3 damageColor_ = {1, 0, 0};
};

}  // namespace hw
