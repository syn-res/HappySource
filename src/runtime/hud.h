// The original in-match HUD (UI_NewHUD/HUD.sgfx) driven as the executable drives it: nested clips set directly
// (display scale, visibility, timeline frames, text), not a root API. Rules and paths from Codex's
// docs/HUD_NATIVE_CONTRACT.md (work/codex/hud_recovery/output/contract.json):
//   HP / AP fill      HUD.HPMPSet.HPGauge / MPGauge   _xscale = min(raw current, 250)               (BD0310)
//   max geometry      HPGageB / MPGageB               _xscale = (8.5*min(max,250) - 40) / 8.1      (BD0410)
//                     flash_HP / flash_AP             setXScale((8.5*min(max,250) + 50) / 9)
//   HP damage trail   HPDamage                        waits 0.5 s, then -0.25 per update            (BCFEA0)
//   EXP               LVGauge frame trunc(60*progress); level >= 5: LVgauge_max instead             (BD0B70)
//   level             Lv.Lv_core.LVtext "{0}" on change; level-up (not to 1): Lv frames 1-40        (BD1060/BD0F80)
//   timer             HUD.MapSet.map_TimeSet: <0 mugen; 0 or >=60 normal; 10..59 red; 1..9 flash    (C08A00)
// Open in the contract and not done here: skill availability / cooldown, the minimap bridge, kill-log formatting,
// the native lifecycle order (ours: initialize, then show base + HUD, INFERRED), the EXP zero-frame boundary.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "as2.h"

namespace hw {

class SgfxPlayer;

struct HudValues {  // the match snapshot (Game::Hud), raw stat units
    float hp = 0, hpMax = 0, ap = 0, apMax = 0, exp = 0;
    int level = 1, seconds = 0;
    bool alive = true;
    float levelExp[6] = {};
    std::string skill[3][3];  // per category (A, B, team): skill record names, empty = no skill
    float ready[3][3] = {};
    int selected[3] = {};     // selected column per category
    float mapAngle = 0;       // minimap rotation, radians clockwise (north's direction on the map ring)
    std::string cls;          // the player's class ("warrior"), for the learning roulette's slot keys
    float arrowAngle = 0;     // the player arrow (MapSet.me), degrees clockwise from up
    std::vector<int> towers;  // tower strip: 0 unbuilt, 1 own team, 2 other team, by tower number
    // The map inside MapSet.map_map (player-centred, rotated): image key in the HUD view's atlases ("" = none), its
    // pixel size, the centre (0..1), the span across the ring, and the icons (positions 0..1 of the image).
    std::string mapImage;
    float mapW = 0, mapH = 0, mapU = 0.5f, mapV = 0.5f, mapSpan = 0.17f;
    struct MapIcon {
        std::string symbol;   // exported mapI_* symbol
        float u = 0, v = 0;
        bool clampToRing = false;  // castles stay on the ring edge when off the view (BD4850 circle clamp)
    };
    std::vector<MapIcon> icons;
    std::string promptKey;   // key help: the bound key's name ("E"), shown as "[ E ]"; empty = no prompt
    std::string promptText;  // its action text (UTF-8, TXHKH*)
    int result = 0;          // 0 playing, 1 won, 2 lost, 3 draw (game set banner)
};

class OriginalHud {
public:
    OriginalHud(As2Vm& vm, SgfxPlayer& player) : vm_(vm), player_(player) {}
    void Start();                              // initialize(), then show base + HUD (after the first frame)
    void Update(const HudValues& v, float dt);  // once per frame, before the movie advances
    // Kill log (HUD.MessageLogSet.Text, frame 1 default): the formatted lines, markup included (UTF-8).
    void SetLog(const std::string& text);
    // HUD display event 4 (scr_HUDOpenGameBattleStart -> descriptor 6, Codex BBB730): the battle-start banner,
    // Overlay.bannerSet.StartSet played once (165 frames, Start_out at 140), the rest of the overlay kept hidden.
    // INFERRED: descriptor 6 is StartSet (the display table at 1690120 is not recovered; the flag variants 95 / 109
    // match the movie's campaign_start / coopStart banners).
    void BattleStart();
    // skill_icon_core1 / core2 frame for a skill record name (frame 1 is the authored empty slot).
    static int IconFrame(const std::string& skill);
    static int IconFrameByKind(const std::string& kind);  // "SKILL_W_SMASH" -> frame (1 if unknown)
    // Learning roulette (C02120 state 1 / C032C0, data UI_common HUD_Common + rouletteSlot_): per slot key
    // ("Warrior00": class, category, column) the item names it cycles through; timing in frames at 60 fps.
    void SetRoulette(std::map<std::string, std::vector<std::string>> slots, int rollFrames, int rollRand, int slowdown,
                     float speedMax, float speedMin);
    std::string log;                            // last applied values (tests)

private:
    As2Value Clip(const std::string& path) const;  // "HUD.HPMPSet.HPGauge" from _root; undefined if missing
    void SetNum(const std::string& path, const char* prop, double v);
    void SetText(const std::string& path, const std::string& text);
    void Show(const std::string& path, bool on);
    void Frame(const std::string& path, int frame0, bool play);  // 0-based frame
    void Timer(int seconds, float dt);
    bool bannerOn_ = false;
    double bannerLastFrame_ = 0;
    void Skills(const HudValues& v);
    void Map(const HudValues& v);

    As2Vm& vm_;
    SgfxPlayer& player_;
    float trail_ = -1, trailWait_ = 0;  // HP damage trail width and its delay accumulator
    int lastLevel_ = -1, lastTimerState_ = -1, lastSeconds_ = -99999;
    float lastHpMax_ = -1, lastApMax_ = -1, timerAnim_ = 0;
    float lastProgress_ = -1;
    int lastResult_ = 0;       // game set banner shown
    std::string lastPrompt_;   // key help text shown last (HUD.HelpTxt)  // EXP progress of the previous update (flash trigger, BD0C80)
    float flashLeft_[2] = {0, 0};  // flash_HP / flash_AP: seconds the max-increase flash stays shown
    std::vector<std::string> iconSymbols_;  // attached icon clips (map_map.icon<i>) and their symbols
    struct Spin {
        bool active = false, flashing = false;
        float t = 0, total = 0, pos = 0, flashT = 0;
        std::vector<int> frames;  // icon frames to cycle through
        int target = 1;
    };
    Spin spin_[3][3];
    bool skillsSeen_ = false;  // the first update records the spawn's skills without a roulette
    std::map<std::string, std::vector<std::string>> rouletteSlots_;
    int rollFrames_ = 35, rollRand_ = 5, slowdown_ = 15;
    float speedMax_ = 12, speedMin_ = 0;
    unsigned rouletteSeed_ = 1;
public:
    float ringX = 0, ringY = 0, ringR = 68;  // the map ring in root stage pixels (centre, radius)
    std::string lastSkill_[3][3] = {{"?", "?", "?"}, {"?", "?", "?"}, {"?", "?", "?"}};
    float lastReady_[3][3] = {{-9, -9, -9}, {-9, -9, -9}, {-9, -9, -9}};
};

}  // namespace hw
