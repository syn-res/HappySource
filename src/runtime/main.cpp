// hwrt: Happy Wars replacement runtime, S1 model viewer.
//
//   hwrt ASSET.bres [--model NAME.rrm] [--textures OTHER.bres]... [--size WxH]
//        [--yaw DEG] [--pitch DEG] [--anim MOTION.bres [--clip NAME.rra] [--frame F]]
//        [--also PATH.bres#NAME.rrm]... [--sky PATH.bres#NAME.rrm]... [--zoom Z] [--pan RIGHT,FORWARD] [--screenshot OUT.bmp]
//   hwrt STAGE.bres --stage   terrain + node-placed props + sky dome (e.g. Data/stage/mini/sligB.bres)
//   hwrt STAGE.bres --play [--team white|black] [--own-tower N]... [--simulate SECONDS] [--navpath X,Z]
//        [--countdown SECONDS] [--test-respawn OPTION]   castle start, tower building, respawn menu (WASD, hold E, 1-9/Tab)
//   hwrt --ui loading [--lang en|jp|fr|gr|it|kr|sp|ch] [--tip TXTIPnnnnn]   (T next tip, L language)
//   hwrt --check DIR        parse every .rrm and .dds in BRES files below DIR (BFBR or plain)
//   hwrt --bfbr-hashes DIR  decode every BFBR file below DIR and print SHA-256 per file
//
// Input: left-drag or arrow keys orbit, WASD pan, wheel or +/- zoom, N/P next/previous model,
// C vertex colour, F wireframe, R reset camera, Space pause animation, [ ] previous/next clip,
// Esc quit. ASSET.bres may be an original BFBR file from Data/ or a decoded BRES.

#include <windows.h>
#include <windowsx.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "anim.h"
#include "bfbr.h"
#include "bres.h"
#include "dds.h"
#include "collision.h"
#include "game.h"
#include "as2.h"
#include "sgfx.h"
#include "sgfx_link.h"
#include "json.h"
#include "navmesh.h"
#include "renderer.h"
#include "rrm.h"
#include "audio.h"
#include "script.h"
#include "strings.h"
#include "ui_controller.h"
#include "ui_flow.h"
#include "dressup.h"
#include "options.h"
#include "save_profile.h"
#include "rewards.h"
#include "ui_input.h"
#include "hud.h"
#include "select_screen.h"

namespace fs = std::filesystem;
using namespace hw;

namespace {

struct Args {
    fs::path bres;
    std::string model;
    std::vector<fs::path> textureBres;
    fs::path screenshot;
    fs::path checkDir;
    fs::path hashDir;
    bool gfxCheck = false;          // --gfx-check: parse every ef_*.gfx in Data/effect/basic_effect.bres
    bool sgfxCheck = false;         // --sgfx-check: parse every .sgfx UI movie in Data/scaleform/*.bres
    bool testUiController = false;  // --test-ui-controller: mock-movie check of the native menu-controller contract
    bool flow = false;              // --ui flow: the original menu flow (multiplay_true + menuButtonParam.json)
    bool resultScreen = false;      // --ui result --result-file F: UI_menu2/result.sgfx filled from a match result
    fs::path resultFile;            // --result-file F: play mode writes Game::ResultJson here when the match ends
    int menuBg = 0;                       // --menu-bg N: UI_menu_bg scene behind --ui flow (-1 none)
    std::string profile;                  // --profile clone: Happy Clone comparison profile (measured approximations)
    std::string hud;                      // --hud text: our text HUD instead of the original UI_NewHUD movie
    float keyHelpAdjust = 0;              // --keyhelp-adjust N: key-help row x shift, movie units (clone profile: 48)
    bool keyHelpAdjustSet = false;
    bool padGlyphs = false;                // --pad-glyphs: show pad button glyphs instead of key caps
    std::string saveFile;                 // --save-file PATH: save profile (default %LOCALAPPDATA%/HappyWarsRebuild)
    fs::path rewardPolicy;                // --reward-policy FILE: local reward rules (rebuild policy; rewards.h)
    std::vector<std::string> equips;      // --equip SLOT=ITEM: equip for --class in the save profile (validated)
    std::vector<std::string> binds;       // --bind FIELD=CODE: set an account-layer key binding in the save profile
    bool resetBindings = false;           // --reset-bindings: account layer back to the installed table values
    bool listBindings = false;
    std::string extract, extractTo;  // --extract ARCHIVE.bres#ENTRY OUT (relative to Data/scaleform, or a Data path)   // --list-bindings: every binding field and its effective key
    std::vector<std::string> grants;      // --grant ITEM[:LEVEL]: add an owned item instance (offline)
    std::string menuContent;              // --menu-content FILE.json: local news / signboard content (offline test data)
    std::string flowScene = "vsc_title";  // --flow-scene vsc_*|MENU: first screen of --ui flow
    std::string flowMatchArgs;   // --flow-match-args "...": extra arguments for the match child (e.g. --test-match 900)
    std::string flowResultArgs;  // --flow-result-args "...": extra arguments for the result-screen child
    fs::path flowReturnShot;     // --flow-return-shot F: back on the menu after match + result: screenshot F, exit
    std::string testEffect;         // --test-effect LABEL: play ef_LABEL.gfx at the player before the screenshot
    fs::path scriptCheckDir;  // --script-check DIR: compile every original .nut with Squirrel 2.1.1
    bool stageSetting = false;  // --stage-setting: run ASSET.bres stage_setting.nut and print the result
    int settingId = 0;          // --setting N: stage_seed.settingID_
    fs::path scriptRun;         // --script-run FILE: run a .nut with the stage natives (diagnostics/tests)
    fs::path mission;           // --mission CAMPAIGN.bres: run its CM:mission00.nut headless
    float missionSeconds = 8;   // --mission-seconds N
    std::string missionWinner;  // --mission-winner white|black: post MESSAGE_GAME_SET_WIN_* at the end
    std::string missionPost;    // --mission-post MESSAGE_NAME: post any MESSAGE_* at the end
    bool audioCheck = false;    // --audio-check: parse Data/audio banks, print cue/wave coverage
    std::string exportWave;     // --export-wave BANK:INDEX OUT.wav (16-bit PCM; ADPCM decoded)
    fs::path exportWavePath;
    std::string playCue;        // --play-cue NAME [--play-seconds N]: play through XAudio2 (manual listening)
    float playSeconds = 5;
    float testMovers = 0;  // --test-movers SECONDS: idle, print Fish / Raft path movers before and after
    int rideMover = -1;    // --ride-mover I: drop the player onto mover I first (raft riding)
    fs::path animBres;
    std::string clip;
    float frame = -1;  // >= 0 fixes the animation frame (screenshots)
    std::string ui;    // rebuilt UI screen: "loading", "title", "movie"
    std::string movie;  // --movie ARCHIVE.bres#NAME.sgfx (Data/scaleform/) for --ui movie
    int movieFrame = 0;  // --movie-frame N (root timeline)
    std::vector<std::string> movieFrames;  // --movie-sprite path=frame (repeatable)
    int movieTree = -1;                    // --movie-tree DEPTH: print the named instance tree and exit
    int movieAdvance = 0;                  // --movie-advance N: play N frames before the screenshot
    int movieLive = -1;                    // --movie-live DEPTH: print the live instance tree after playing
    std::string selectScreen;              // --select-screen first|respawn: UI_Select on the proxy contract (research)
    std::vector<std::string> movieCalls;   // --movie-call "path.func(a,b)": call into the movie (as the game does)
    std::vector<std::string> movieStrings;  // --movie-string KEY: translated string with key names expanded
    std::vector<std::string> movieShows;   // --movie-show PATH: make an instance visible (research / blend checks)
    std::vector<std::string> movieGets;    // --movie-get PATH: print a movie value after the run
    std::string padInput;                  // --pad-input "ddown,a,wait:10": scripted XInput states (headless)
    std::string movieInput;                // --movie-input "down,enter,wait:10": scripted keys after --movie-advance
    std::vector<std::string> also;  // extra scene models: PATH.bres#NAME.rrm
    std::vector<std::string> sky;   // sky models, drawn around the camera
    bool stage = false;             // ASSET.bres is a stage: add its props and sky
    bool play = false;              // walk a character on the stage (implies stage)
    float simulate = 0;             // seconds of scripted forward input before a screenshot
    bool simulateGimmick = false;   // --simulate-gimmick: the scripted run also holds the gimmick key (E)
    std::string findText;           // --find-text TEXT: print dictionary keys whose English text contains TEXT
    Team team = Team::White;        // play-mode side
    std::vector<int> ownTowers;     // debug: towers owned by the player's team at start
    std::vector<int> hudEvents;     // --hud-event N: queue a HUD display event at match start (4 = battle start)
    int hudFrames = 30;             // --hud-frames N: HUD movie frames run before a headless screenshot
    int testRespawnChoice = -1;     // test: die, pick this respawn option, wait out the timer
    int testRespawnCount = 1;       // --test-respawn-count N: repeat that die / respawn cycle N times
    bool routeReport = false;       // --route-report: print each team's graph routes (castle -> towers, enemy gate)
    std::vector<float> testForceRespawn;  // --test-force-respawn X,Y,Z,YAW: as scr_PlayerSetForceRespawnPosition
    std::string testSelect;         // --test-select KEYS: die, drive the original select screen with KEYS, respawn
    int testLevelUp = 0;            // --test-levelup N: N debug level-ups with the HUD running (the learning roulette)
    bool autoDialogs = false;       // --auto-dialogs: mission dialogs advance a page per second (headless runs)
    float testTutorial = 0;         // --test-tutorial S: a test autopilot plays the mission for S seconds (headless)
    float countdown = 5;            // pre-match countdown (GameStartCountDown default)
    float finalYaw = 1e9f;          // test: camera yaw (degrees) after scripted movement
    int testBuild = 0;              // test: stand at tower N and hold the gimmick key
    int opponents = 1;              // enemy warriors (runtime bot)
    std::string playMission = PlayOptions{}.mission;  // --play-mission FILE (under Data/) | --no-mission
    float opponentNear = -1;        // test: place opponent 1 this far in front of the player (negative: behind)
    bool passiveOpponents = false;  // test: opponents stand still
    float testAttack = 0;           // test: press attack every frame for up to N seconds
    fs::path dataOverlay;           // --data-overlay DIR: edited resources replacing Data files (asset authoring)
    bool testShot = false;          // --test-shot N: as --test-attack, holding the shot button (mage family) instead
    float testGuard = 0;            // test: hold guard for N seconds
    float testIdle = 0;             // test: no input for N seconds
    int level = 1;                  // player's PlayerJobParam level
    std::string skillPattern;       // --skill-pattern patNNN: force a SkillObtainingPattern (else weighted pick)
    bool audio = false;             // --audio: play sound in headless runs too
    std::string testSiege;          // test: attack the enemy "castle" monument or "gate" until it falls
    int allies = 0;                 // --allies N: bot warriors on the player's team
    int testSkill = 0;              // --test-skill 1|2|3: use skill A/B once, then twice more after its cool time
    std::string testSiegeWeapon;    // --test-siege-weapon Cannon|Ballista
    std::string testBuildSiege;     // --test-build-siege Cannon|Ballista|BatteringRam|Ladder
    bool testRegen = false;         // --test-regen: wound the player, log HP/AP each second for 6 s
    float testFall = 0;             // --test-fall H: lift the player H units and let them fall for 3 s
    std::vector<std::pair<float, float>> probeGround;  // --probe-ground X,Z: print the stage collision floor there
    std::string testEnchant;        // --test-enchant enc_<element>_attack: enchant the player before other tests
    bool testSkillSteer = false;    // --test-skill-steer: hold the stick right during --test-skill (spell cursor)
    float testSkillReleaseAt = 0;   // --test-skill-release-at D: hold the --test-skill key until the spell marker is D out
    float testSkillHold = 0;        // --test-skill-hold S: hold the --test-skill key S seconds, then release (one cast)
    bool testEnchantAlly = false;   // --test-enchant-ally: during --test-skill, the stick points at the nearest ally
    bool testSpecialAttack = false; // --test-special-attack: press the Super Enchant Attack key once, then wait 2 s
    bool testRobot = false;         // --test-robot: summon the Ultimate Weapon robot, then attack for 8 s
    std::string testPlace;          // --test-place own-castle|castle|gate: stand there before other tests
    std::string difficulty;         // --difficulty NORMAL|HARD|SUPER_HARD|COM_NORMAL|COM_HARD|COM_SUPER_HARD
    std::string playerClass = "warrior", botClass = "warrior";  // --class C, --bot-class C
    std::vector<std::string> playerSkills;  // --skills Name[,Name...] (PlayerSkillParam names, e.g. Fury,SuperGuard)
    float testMatch = 0;            // --test-match S: run the match (player idle) up to S seconds or until it ends
    float testMatchLog = 60;        // --test-match-log S: state log interval
    bool testMenu = false;          // test: die and capture the respawn menu
    bool navpath = false;
    bool walkTo = false;            // test: follow the navmesh path to this point with the controller
    float walkX = 0, walkY = 0, walkZ = 0;
    float navX = 0, navZ = 0;       // --navpath goal
    float zoom = 1, panRight = 0, panForward = 0;
    std::string lang = "en";
    std::string tip;
    fs::path dataDir = "Data";
    uint32_t width = 1280, height = 720;
    float yaw = 35, pitch = 20;
    bool pitchSet = false;  // --pitch given explicitly
};

struct App {
    Args args;
    std::vector<std::tuple<size_t, size_t, std::string>> uvBindings;  // stage .rrt tracks: mesh, material, name
    std::unique_ptr<SgfxMovie> movie;              // --ui movie
    std::unique_ptr<SgfxPlayer> moviePlayer;       // its live instance tree
    std::unique_ptr<As2Vm> movieVm;                // its ActionScript
    std::map<std::string, DdsImage> movieAtlases;  // its archive's DDS files, decoded to BGRA
    Ui::MovieState movieState;
    std::unique_ptr<Audio> movieAudio;     // system sounds requested by the movie (ShotSe)
    PadInput moviePad;
    float movieClock = 0;
    std::unique_ptr<MenuFlow> flow;        // --ui flow
    bool cameraReverse = false;            // options: invert vertical look in play
    std::unique_ptr<SgfxMovie> bgMovie;    // UI_menu_bg menu_bg.sgfx: the animated menu backdrop behind the flow
    std::unique_ptr<SgfxPlayer> bgPlayer;
    std::map<const SgfxInstance*, std::pair<float, float>> keyHelpBase;  // ApplyKeyHelpAdjust: (base tx, written tx)
    // A host screen on another original movie, opened from the flow (MenuFlow::openScreen) and drawn over the
    // backdrop instead of the flow movie until it closes (MenuFlow::Return).
    struct HostScreen {
        std::string scene;
        std::unique_ptr<SgfxMovie> movie;
        std::unique_ptr<SgfxPlayer> player;
        std::unique_ptr<As2Vm> vm;
        std::map<std::string, DdsImage> atlases;
        Ui::MovieState state;
        SaveProfile save;
        std::unique_ptr<DressUpInventory> dressUp;
        struct Cell { SgfxInstance* inst; unsigned w, h; };
        std::map<int, Cell> menuCells;  // Dress-Up grid cell images (img://menu<i>)
        std::unique_ptr<Game> previewGame;  // data-only Game for the Dress-Up character preview
        DdsImage previewImage;
        std::string previewKey;
        std::unique_ptr<OptionsScreen> options;
        bool closing = false;
        std::function<bool(int code)> onKey;  // a host-side controller (Tutorial); true = handled
        int cursor = 1;                       // Tutorial: focused row (1-based, Back last)
    };
    std::unique_ptr<HostScreen> host;
    // A native dialog over the menus (the original's own dialog layer: tutorial prompt, notices): UI_dialog's
    // Gemini.MultiDialog on its own player and VM, drawn above the flow, taking the keys while open.
    struct DialogOverlay {
        std::unique_ptr<SgfxMovie> movie;
        std::unique_ptr<SgfxPlayer> player;
        std::unique_ptr<As2Vm> vm;
        std::map<std::string, DdsImage> atlases;
        Ui::MovieState state;
        std::function<void(bool yes)> done;
        bool closing = false, yes = false;
    };
    std::unique_ptr<DialogOverlay> dialog;
    std::map<std::string, DdsImage> bgAtlases;
    Ui::MovieState bgState;
    KeyBindings keys;                      // [action] tokens in PC strings
    std::unique_ptr<SgfxMovie> glyphMovie;  // UI_keyhelp2 keyhelp2.sgfx: key glyph symbols
    std::map<std::string, DdsImage> glyphAtlases;
    std::unique_ptr<SgfxMovie> fontMovie;  // Font_<lang>.sgfx: the game's fonts (DefineFont3 glyph outlines)
    std::map<std::string, const SgfxFont*> fontLibrary;
    HANDLE match = nullptr;                // running child launched from the flow (the match, then the result screen)
    int matchStage = 0;                    // 1 match running, 2 result screen running
    fs::path matchResult;                  // the match's --result-file
    std::string matchStageFile;            // the stage being played (its theme sets the backdrop afterwards)
    std::unique_ptr<ResultScreen> result;  // --ui result
    float matchOverTime = -1;              // play mode with --result-file: seconds since the match ended
    bool returned = false;                 // the flow is back from match + result
    size_t liveStep = 0;                   // --movie-input in a live window: next step
    int liveWait = 0, liveUp = 0, returnedFrames = -1;
    Bres bres;
    std::vector<Bres> textureBres;
    std::vector<const BresEntry*> models;
    size_t current = 0;
    std::vector<Clip> clips;
    size_t clip = 0;
    std::unique_ptr<Skinner> skinner;
    float frame = 0;
    bool paused = false;
    std::vector<float> skinnedPos, skinnedNrm;
    std::unique_ptr<Game> game;  // --play
    // The original in-match HUD movie (UI_NewHUD/HUD.sgfx) driven by OriginalHud (hud.h); --hud text keeps ours.
    struct HudMovie {
        std::unique_ptr<SgfxMovie> movie;
        std::unique_ptr<SgfxPlayer> player;
        std::unique_ptr<As2Vm> vm;
        std::map<std::string, DdsImage> atlases;
        Ui::MovieState state;
        std::unique_ptr<OriginalHud> hud;
    };
    std::unique_ptr<HudMovie> hudMovie;
    std::unique_ptr<SelectScreen> select;  // --select-screen
    // In-match respawn / class select (UI_Select on its own player and VM), open while the player is dead.
    struct SelectOverlay {
        std::unique_ptr<SgfxMovie> movie;
        std::unique_ptr<SgfxPlayer> player;
        std::unique_ptr<As2Vm> vm;
        std::map<std::string, DdsImage> atlases;
        Ui::MovieState state;
        std::unique_ptr<SelectScreen> screen;
        bool closing = false;
        std::string cls, tag;
    };
    std::unique_ptr<SelectOverlay> matchSelect;
    // Mission dialog (scr_OpenDialog): UI_tutorial/tutorial.sgfx showing a dialogDocs.json document page by page.
    struct DocOverlay {
        std::unique_ptr<SgfxMovie> movie;
        std::unique_ptr<SgfxPlayer> player;
        std::unique_ptr<As2Vm> vm;
        std::map<std::string, DdsImage> atlases;
        Ui::MovieState state;
        std::string doc;
        std::vector<std::array<std::string, 4>> pages;  // textId, drawType, pic1, pic2
        size_t page = 0;
        float shown = 0;   // seconds on this page (headless auto-advance)
        float closing = -1;
    };
    std::unique_ptr<DocOverlay> matchDoc;
    std::function<void(size_t)> matchDocShow;
    bool matchSelectSent = false;  // the sortie was sent for this death
    DdsImage stageMinimap;         // decoded minimap_<stage>.dds (when its map mapping is established)
    size_t hudLogCount = size_t(-1);  // defeats already shown in the HUD kill log
    PlayInput pendingInput;      // keys pressed since the last frame
    std::map<int, bool> keyWasDown;  // PollInput: previous state per binding code (press edges)
    StringTable strings;
    std::string lang;
    std::vector<std::string> tips;
    size_t tip = 0;
    Renderer renderer;
    Camera camera;
    RenderOptions options;
    bool dragging = false;
    POINT last = {};
    HWND hwnd = nullptr;
    struct Title {  // --ui title: class / stage / bot counts, then launch play in a new process
        int row = 0, cls = 0, stage = 0, opponents = 3, allies = 2;
        std::vector<std::pair<std::string, std::wstring>> stages;  // file stem, localized name
    } title;
};

App* g_app = nullptr;

// Title menu: classes (PlayerJobParam) with their localized names (TXSTN*; the sylph shows as "Zephyr" in en).
const struct {
    const char* cls;
    const char* text;
} kTitleClasses[] = {{"warrior", "TXSTN10000"}, {"berserker", "TXSTN10001"}, {"cleric", "TXSTN20000"},
                     {"engineer", "TXSTN20001"}, {"mage", "TXSTN30000"}, {"sylph", "TXSTN30001"}};

std::wstring TitleMenu(const App& app) {
    const auto& t = app.title;
    auto row = [&](int i, const std::wstring& label, const std::wstring& value) {
        const bool sel = t.row == i;
        return (sel ? L"<font color=\"#ffd040\">> " : L"   ") + label + (value.empty() ? L"" : L":  " + value) +
               (sel ? L"</font>" : L"") + L"\n";
    };
    std::wstring s;
    // "<" would start a markup tag (ParseMarkup), so the selector arrows are U+25C0 / U+25B6.
    const std::wstring l = L"◀ ", r = L" ▶";
    s += row(0, app.strings.Get("TXMRT00032"), l + app.strings.Get(kTitleClasses[t.cls].text) + r);  // "Class"
    s += row(1, L"Stage", t.stages.empty() ? L"-" : l + t.stages[t.stage].second + r);
    s += row(2, L"Opponents", l + std::to_wstring(t.opponents) + r);
    s += row(3, L"Allies", l + std::to_wstring(t.allies) + r);
    s += row(4, app.strings.Get("TXMIC00003"), L"");  // "Start"
    return s;
}

void LaunchFromTitle(App& app) {
    const auto& t = app.title;
    if (t.stages.empty()) return;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const fs::path stage = app.args.dataDir / "stage" / "mini" / (t.stages[t.stage].first + ".bres");
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" \"" + stage.wstring() + L"\" --play --audio --data \"" +
                       app.args.dataDir.wstring() + L"\" --class " +
                       std::wstring(kTitleClasses[t.cls].cls, kTitleClasses[t.cls].cls + strlen(kTitleClasses[t.cls].cls)) +
                       L" --opponents " + std::to_wstring(t.opponents) + L" --allies " + std::to_wstring(t.allies);
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DestroyWindow(app.hwnd);
    } else {
        std::fprintf(stderr, "title: could not start play (error %lu)\n", GetLastError());
    }
}

bool TitleKey(App& app, WPARAM key) {
    auto& t = app.title;
    const int dir = key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : 0;
    auto cycle = [](int v, int d, int n) { return (v + d + n) % n; };
    switch (key) {
    case VK_UP: t.row = cycle(t.row, -1, 5); return true;
    case VK_DOWN: t.row = cycle(t.row, 1, 5); return true;
    case VK_LEFT:
    case VK_RIGHT:
        if (t.row == 0) t.cls = cycle(t.cls, dir, 6);
        if (t.row == 1 && !t.stages.empty()) t.stage = cycle(t.stage, dir, int(t.stages.size()));
        if (t.row == 2) t.opponents = std::clamp(t.opponents + dir, 0, 9);
        if (t.row == 3) t.allies = std::clamp(t.allies + dir, 0, 9);
        return true;
    case VK_RETURN:
        if (t.row == 4) LaunchFromTitle(app);
        return true;
    }
    return false;
}

std::string Stem(const std::string& name) {
    auto slash = name.find_last_of("/\\:");
    std::string base = slash == std::string::npos ? name : name.substr(slash + 1);
    auto dot = base.find_last_of('.');
    return dot == std::string::npos ? base : base.substr(0, dot);
}

const BresEntry* FindTexture(const App& app, const std::string& texture) {
    if (texture.empty()) return nullptr;
    std::string want = Stem(texture) + ".dds";
    if (auto* e = app.bres.Find(want)) return e;
    for (const auto& b : app.textureBres)
        if (auto* e = b.Find(want)) return e;
    return nullptr;
}

// Resolves material textures; images keeps the decoded data alive until upload.
std::vector<const DdsImage*> LoadTextures(const App& app, const Model& model, const Bres* local,
                                          std::vector<std::unique_ptr<DdsImage>>& images) {
    std::vector<const DdsImage*> textures;
    for (const auto& mat : model.materials) {
        const BresEntry* tex = nullptr;
        if (local && !mat.texture.empty()) tex = local->Find(Stem(mat.texture) + ".dds");
        if (!tex) tex = FindTexture(app, mat.texture);
        if (!tex) {
            if (!mat.texture.empty())
                std::fprintf(stderr, "  texture not found: %s (material %s)\n", mat.texture.c_str(), mat.name.c_str());
            textures.push_back(nullptr);
            continue;
        }
        try {
            images.push_back(std::make_unique<DdsImage>(ParseDds(tex->data)));
            textures.push_back(images.back().get());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "  %s: %s\n", tex->name.c_str(), e.what());
            textures.push_back(nullptr);
        }
    }
    return textures;
}

// Stage .rrt UV animation (docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md, RRT layout): the file sharing the model's
// stem; five u32 at 0xA0 (track offset, count, key offset, count, frames; offsets from 0x20); 160-byte tracks
// (name[128], three (firstKey, keyCount) channels, 8 bytes); 20-byte keys (u32 frame, float4). Track names split at the
// last underscore into the model's material name and a suffix. INFERRED: channel 0's first two floats are the U / V
// offset, suffix 0 is the material's (only) texture; other suffixes (sligBstageobj lamp "1") are not applied.
void BindUvAnimations(App& app, size_t mesh, const Model& model, const std::string& modelName, const Bres& bres) {
    const std::string stem = Stem(modelName);
    const BresEntry* rrt = bres.Find(stem + ".rrt");
    if (!rrt) return;
    const Bytes& d = rrt->data;
    auto u32 = [&](size_t o) {
        if (o + 4 > d.size()) throw std::runtime_error(stem + ".rrt: truncated");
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
    const uint32_t trackOff = u32(0xA0), tracks = u32(0xA4), keyOff = u32(0xA8), frames = u32(0xB0);
    size_t bound = 0, skipped = 0;
    for (uint32_t i = 0; i < tracks; ++i) {
        const size_t t = 0x20 + size_t(trackOff) + 160ull * i;
        if (t + 160 > d.size()) throw std::runtime_error(stem + ".rrt: track out of range");
        const std::string name(reinterpret_cast<const char*>(d.data() + t), strnlen(reinterpret_cast<const char*>(d.data() + t), 128));
        const size_t us = name.rfind('_');
        const std::string material = us == std::string::npos ? name : name.substr(0, us);
        const std::string slot = us == std::string::npos ? "" : name.substr(us + 1);
        size_t mi = model.materials.size();
        for (size_t k = 0; k < model.materials.size(); ++k)
            if (model.materials[k].name == material) mi = k;
        const uint32_t first = u32(t + 128), count = u32(t + 132);
        if (mi == model.materials.size() || slot != "0" || count == 0) {
            ++skipped;
            std::printf("uv animation: %s.rrt track %s not applied (%s)\n", stem.c_str(), name.c_str(),
                        mi == model.materials.size() ? "no such material" : slot != "0" ? "texture slot not 0" : "no keys");
            continue;
        }
        std::vector<Renderer::UvKey> keys;
        for (uint32_t k = 0; k < count; ++k) {
            const size_t o = 0x20 + size_t(keyOff) + 20ull * (first + k);
            keys.push_back({float(u32(o)), f32(o + 4), f32(o + 8)});
        }
        app.renderer.AddUvAnimation(mesh, mi, std::move(keys), float(frames));
        app.uvBindings.push_back({mesh, mi, material});
        ++bound;
    }
    std::printf("uv animation: %s.rrt on %s, %zu tracks bound, %zu not applied, %u frames\n", stem.c_str(),
                modelName.c_str(), bound, skipped, frames);
}

void LoadExtras(App& app) {
    std::vector<std::pair<std::string, bool>> specs;
    for (const auto& s : app.args.also) specs.push_back({s, false});
    for (const auto& s : app.args.sky) specs.push_back({s, true});
    for (const auto& [spec, sky] : specs) {
        auto hash = spec.find('#');
        if (hash == std::string::npos) throw std::runtime_error("--also expects PATH.bres#NAME.rrm");
        Bres b = LoadBres(spec.substr(0, hash));
        const BresEntry* e = b.Find(spec.substr(hash + 1));
        if (!e) throw std::runtime_error("model not found: " + spec);
        Model m = ParseRrm(e->data);
        std::vector<std::unique_ptr<DdsImage>> images;
        const size_t mesh = app.renderer.AddModel(m, LoadTextures(app, m, &b, images), sky);
        BindUvAnimations(app, mesh, m, e->name, b);
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};  // from the vertex data (edits show)
        for (size_t i = 0; i + 2 < m.positions.size(); i += 3)
            for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], m.positions[i + k]), hi[k] = std::max(hi[k], m.positions[i + k]);
        std::printf("added %s: %u vertices, %zu triangles, bounds (%.0f, %.0f, %.0f)..(%.0f, %.0f, %.0f)\n", e->name.c_str(),
                    m.vertexCount, m.indices.size() / 3, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
    }
}

void LoadCurrent(App& app) {
    const BresEntry* entry = app.models[app.current];
    Model model = ParseRrm(entry->data);
    std::vector<std::unique_ptr<DdsImage>> images;
    std::vector<const DdsImage*> textures = LoadTextures(app, model, nullptr, images);
    app.renderer.SetModel(model, textures);
    app.uvBindings.clear();
    BindUvAnimations(app, 0, model, entry->name, app.bres);
    app.skinner = std::make_unique<Skinner>(model, entry->data);
    if (!app.skinner->Valid()) app.skinner.reset();
    std::printf("%s: %u vertices, %zu triangles, %zu submeshes, %zu materials", entry->name.c_str(),
                model.vertexCount, model.indices.size() / 3, model.submeshes.size(), model.materials.size());
    if (app.skinner) std::printf(", %zu joints", app.skinner->JointCount());
    std::printf("\n");
    LoadExtras(app);  // SetModel cleared the scene's extra meshes
    if (app.hwnd) {
        std::wstring title = L"hwrt - " + std::wstring(entry->name.begin(), entry->name.end()) +
                             L"   [drag/arrows orbit, WASD pan, wheel zoom, N/P model, [ ] clip, Space pause, "
                             L"C colour, F wire, R reset]";
        SetWindowTextW(app.hwnd, title.c_str());
    }
}

const Clip* CurrentClip(const App& app) {
    return app.skinner && !app.clips.empty() ? &app.clips[app.clip] : nullptr;
}

void SelectClip(App& app, size_t index) {
    if (app.clips.empty()) return;
    app.clip = index % app.clips.size();
    app.frame = 0;
    if (app.skinner)
        std::printf("clip %s: %u frames, %zu/%zu tracks bound\n", app.clips[app.clip].name.c_str(),
                    app.clips[app.clip].frames, app.skinner->BoundTracks(app.clips[app.clip]),
                    app.clips[app.clip].tracks.size());
}

void Animate(App& app, float seconds) {
    if (!app.skinner) return;
    if (!app.paused) app.frame += seconds * 30.0f;  // playback rate assumed to be 30 fps
    app.skinner->Pose(CurrentClip(app), app.frame, app.skinnedPos, app.skinnedNrm);
    app.renderer.UpdateVertices(app.skinnedPos, app.skinnedNrm);
}

const char* const kLanguages[] = {"en", "jp", "fr", "gr", "it", "kr", "sp", "ch"};

void LoadLanguage(App& app, const std::string& lang) {
    app.strings.Load(app.args.dataDir, lang);
    app.lang = lang;
    app.tips = app.strings.KeysWithPrefix("TXTIP");
    if (app.tips.empty()) throw std::runtime_error("no tips in language " + lang);
    app.tip = std::min(app.tip, app.tips.size() - 1);
    std::printf("language %s: %zu strings, %zu tips\n", lang.c_str(), app.strings.Size(), app.tips.size());
}

bool StartChild(App& app, const std::wstring& args);
bool ShowDialog(App& app, const std::string& message, std::function<void(bool yes)> done);

std::wstring Wide(const std::string& s) {
    std::wstring w(size_t(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), int(w.size()));
    return w;
}

// Result screen: grant the local post-match rewards into the offline save (rewards.h; REBUILD POLICY — Revival's awards
// come from its service). Once per match id: a repeat visit to the result or a restart grants nothing more; a match
// without a result file (quit / cancelled) never gets here.
void ClaimMatchRewards(const Args& args) {
    std::ifstream in(args.resultFile, std::ios::binary);
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    Json result;
    try { result = Json::Parse(ss.str()); } catch (const std::exception& e) {
        std::printf("reward: result unreadable (%s)\n", e.what());
        return;
    }
    SaveProfile save;
    const fs::path file = args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(args.saveFile);
    if (!save.Load(file, args.dataDir)) return;
    const RewardPolicy policy = LoadRewardPolicy(args.rewardPolicy, file);
    const Json catalog = LoadJson(args.dataDir / "json" / "item" / "ItemSeedParam.json")["JsonItemParam"]["itemSeedParam_"];
    std::string note;
    const auto granted = ApplyMatchRewards(save, result, policy, catalog, &note);
    for (const auto& r : granted)
        std::printf("reward: earned %s (%s) as %s, level %d [%s; rebuild policy]\n", r.id.c_str(),
                    catalog[r.id]["Name"].String().c_str(), r.uid.c_str(), r.level, r.outcome.c_str());
    std::printf("reward: %s\n", note.c_str());
    if (!granted.empty() || note.find("already") == std::string::npos) {
        if (save.Save()) std::printf("reward: saved %s\n", file.string().c_str());
        else std::printf("reward: cannot write %s\n", file.string().c_str());
    }
}

// --result-file: the finished match's result (Game::ResultJson) for the result screen.
void WriteResult(App& app) {
    std::FILE* f = _wfopen(app.args.resultFile.c_str(), L"wb");
    if (!f) {
        std::fprintf(stderr, "result: cannot write %s\n", app.args.resultFile.string().c_str());
        return;
    }
    const std::string json = app.game->ResultJson();
    std::fwrite(json.data(), 1, json.size(), f);
    std::fclose(f);
    std::printf("result written: %s", json.c_str());
}

// Skirmish launch from the menu flow: the match runs as a child process of this runtime (its own window); the flow
// window hides until it exits. Skirmish fills 15 a side: Happy Clone's Snowman skirmish had 15 + 15
// (v3_classselect.png, 2026-11-02) although the stage table's PlayerNum is 18, and no data file holds a skirmish
// count (OBSERVED; may be a revival-side setting). A 15-a-side match simulates cleanly. Earlier: 5 a side (ASSUMED).
// Difficulty: Easy/Normal/Hard -> GameEnvironment COM_NORMAL/COM_HARD/COM_SUPER_HARD (INFERRED from order).
void LaunchSkirmish(App& app, const StageEntry& s, int difficulty) {
    static const char* const kCom[] = {"COM_NORMAL", "COM_HARD", "COM_SUPER_HARD"};
    const int side = 15;
    (void)s.playerNum;  // the table's online size (Snowman 18) is not the skirmish size
    std::string args = std::string(" --play --audio --difficulty ") + kCom[std::clamp(difficulty, 0, 2)] +
                       " --allies " + std::to_string(side - 1) + " --opponents " + std::to_string(side) +
                       " --bot-class profiles";  // mixed warrior / cleric / mage bots, as Revival's skirmish roster
    if (ActionRunner::FramesPerSecond != 60.0f)  // keep the chosen action timing in the match child
        args += " --action-fps " + std::to_string(int(ActionRunner::FramesPerSecond));
    if (!app.args.flowMatchArgs.empty()) args += " " + app.args.flowMatchArgs;
    if (!app.args.saveFile.empty()) args += " --save-file \"" + app.args.saveFile + "\"";  // same save in the match
    std::printf("ui launch skirmish %s (%s)%s\n", s.file.c_str(), s.nameKey.c_str(), args.c_str());
    if (!app.args.screenshot.empty()) return;  // headless runs record the request only
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    app.matchResult = fs::path(tmp) / ("hwrt_result_" + std::to_string(GetCurrentProcessId()) + ".json");
    std::error_code ec;
    fs::remove(app.matchResult, ec);
    const fs::path stage = app.args.dataDir / "stage" / "mini" / (s.file + ".bres");
    if (!StartChild(app, L"\"" + stage.wstring() + L"\" --data \"" + app.args.dataDir.wstring() + L"\"" +
                             std::wstring(args.begin(), args.end()) + L" --result-file \"" + app.matchResult.wstring() + L"\""))
        return;
    app.matchStage = 1;
    app.matchStageFile = s.file;
    if (app.movieAudio) app.movieAudio->StopAll();
    ShowWindow(app.hwnd, SW_HIDE);
}

// Save-profile edits from the command line (the offline stand-in for Dress-Up and grants): --grant adds items,
// --equip SLOT=ITEM equips for --class after the game's checks. Prints each result; 1 if any edit was rejected.
int EditSave(const Args& args) {
    SaveProfile save;
    const fs::path file = args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(args.saveFile);
    if (!save.Load(file, args.dataDir)) return 1;
    const Json items = LoadJson(args.dataDir / "json" / "item" / "ItemSeedParam.json")["JsonItemParam"]["itemSeedParam_"];
    int bad = 0;
    // Key bindings (account layer, persisted as settings "bind.<field>"): --reset-bindings writes the installed table
    // values (so the clone default no longer applies); --bind FIELD=CODE sets one (code: VK or 256/512/1024 mouse).
    if (args.resetBindings || !args.binds.empty()) {
        KeyBindings keys;
        keys.Load(args.dataDir);
        const auto table = keys.TableLayer();
        bool any = false;
        for (const auto& [k, v] : save.settings) any = any || k.rfind("bind.", 0) == 0;
        if (args.resetBindings) {
            for (auto it = save.settings.begin(); it != save.settings.end();)
                it = it->first.rfind("bind.", 0) == 0 ? save.settings.erase(it) : std::next(it);
            for (const auto& [field, code] : KeyBindings::CloneAccountDefaults())
                save.settings["bind." + field] = keys.Code(field);  // table value: the account layer is neutral
            std::printf("save: key bindings reset to the installed defaults\n");
        } else if (!any) {
            for (const auto& [field, code] : KeyBindings::CloneAccountDefaults()) save.settings["bind." + field] = code;
        }
        for (const std::string& b : args.binds) {
            const size_t eq = b.find('=');
            const std::string field = b.substr(0, eq);
            if (eq == std::string::npos || keys.Code(field) < 0) {
                std::printf("save: bind %s rejected: no such binding field\n", b.c_str());
                ++bad;
                continue;
            }
            const int code = KeyBindings::CodeByName(b.substr(eq + 1));
            if (code < 0) {
                std::printf("save: bind %s rejected: unknown key\n", b.c_str());
                ++bad;
                continue;
            }
            save.settings["bind." + field] = code;
            std::printf("save: bind %s = %d\n", field.c_str(), code);
        }
        (void)table;
    }
    for (const std::string& grant : args.grants) {  // ITEM or ITEM:LEVEL; every grant is a new owned instance
        const size_t colon = grant.find(':');
        const std::string id = grant.substr(0, colon);
        const int level = colon == std::string::npos ? 1 : std::max(1, std::atoi(grant.c_str() + colon + 1));
        if (items[id].type() != Json::Type::Object) {
            std::printf("save: grant %s rejected: no such item\n", id.c_str());
            ++bad;
            continue;
        }
        const std::string uid = save.Add(id, level);
        std::printf("save: granted %s (%s) as %s, level %d\n", id.c_str(), items[id]["Name"].String().c_str(),
                    uid.c_str(), level);
    }
    for (const std::string& e : args.equips) {  // SLOT=ITEM (an owned copy: highest level) or SLOT=uN (that instance)
        const size_t eq = e.find('=');
        const std::string slot = e.substr(0, eq), id = eq == std::string::npos ? "" : e.substr(eq + 1);
        std::string uid;
        const std::string why = save.Equip(items, args.dataDir, args.playerClass, slot, id, &uid);
        if (why.empty())
            std::printf("save: %s %s=%s equipped (instance %s, %s level %d)\n", args.playerClass.c_str(), slot.c_str(),
                        id.c_str(), uid.c_str(), save.Find(uid)->id.c_str(), save.Find(uid)->level);
        else std::printf("save: %s %s=%s rejected: %s\n", args.playerClass.c_str(), slot.c_str(), id.c_str(), why.c_str()), ++bad;
    }
    if (!save.Save()) {
        std::printf("save: cannot write %s\n", file.string().c_str());
        return 1;
    }
    std::printf("save: written %s\n", file.string().c_str());
    return bad ? 1 : 0;
}

// The flow's child processes run this same runtime: the match (play mode), then the original result screen.
bool StartChild(App& app, const std::wstring& args) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + args;
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        std::fprintf(stderr, "flow: could not start a child process (error %lu)\n", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    app.match = pi.hProcess;
    return true;
}

// Keyboard key caps for the pad glyph names in key help (keyhelp2.sgfx exports both sets). The clone shows
// button_a as Enter, button_b as Esc and button_x as X; the rest follow the CLIK key mapping the movies use
// (Backspace = BACK, PageUp/PageDown = PAGE_UP/PAGE_DOWN) and key_y by name (INFERRED). Unlisted names stay pad glyphs.
std::map<std::string, std::string> KeyboardGlyphs() {
    return {{"button_a", "key_enter"}, {"button_b", "key_esc"}, {"button_x", "key_x"}, {"button_y", "key_y"},
            {"button_back", "key_bs"}, {"button_lb", "key_pgup"}, {"button_rb", "key_pgdn"}};
}

void MovieKey(App& app, int code, bool down);

// --movie-input in a live window (no --screenshot): one step per movie frame, as the headless runner does.
void LiveInput(App& app) {
    if (!app.args.screenshot.empty() || app.args.movieInput.empty() || app.match) return;
    static const std::vector<InputStep> steps = ParseInputScript(app.args.movieInput);
    if (app.liveUp) {
        MovieKey(app, app.liveUp, false);
        app.liveUp = 0;
        return;
    }
    if (app.liveWait > 0) {
        --app.liveWait;
        return;
    }
    if (app.liveStep >= steps.size()) return;
    const InputStep& st = steps[app.liveStep++];
    if (!st.code) {
        app.liveWait = st.frames;
        return;
    }
    MovieKey(app, st.code, true);
    app.liveUp = st.code;
}

// Happy Clone comparison profile (--profile clone): key-help row adjustment. MEASURED APPROXIMATION, not recovered
// behaviour: the clone's key-help row sits ~48 movie units right of ours at 1280x720 on every compared screen
// (docs/UI_REBUILD.md, docs/UI_CONTROLLER_RECOVERY.md "Reference differences"). Applied after script layout to each
// KeyHelp.Core container (an instance "keyHelp" with a btn1 child), in movie units through the parent transform.
// The offset is re-derived from the unadjusted position every frame: if the timeline or a script rewrote the
// container's x since our last write, that value becomes the new base, so the shift never accumulates. Moving the
// container moves its buttons, so their click/rollover bounds follow the visible row.
void ApplyKeyHelpAdjust(App& app) {
    if (app.args.keyHelpAdjust == 0 && app.keyHelpBase.empty()) return;
    std::function<void(SgfxInstance&, float)> walk = [&](SgfxInstance& c, float parentScale) {
        for (auto& [d, ch] : c.children) {
            if (ch->kind != SgfxInstance::Kind::Sprite) continue;
            if (ch->name == "keyHelp" && ch->Child("btn1")) {
                auto it = app.keyHelpBase.find(ch.get());
                if (it == app.keyHelpBase.end() || ch->matrix.tx != it->second.second)  // new or moved by its owner
                    it = app.keyHelpBase.insert_or_assign(ch.get(), std::make_pair(ch->matrix.tx, ch->matrix.tx)).first;
                const float local = parentScale > 1e-6f ? app.args.keyHelpAdjust * 20 / parentScale : 0;
                ch->matrix.tx = it->second.first + local;
                it->second.second = ch->matrix.tx;
            }
            walk(*ch, parentScale * std::hypot(ch->matrix.a, ch->matrix.b));
        }
    };
    walk(app.moviePlayer->Root(), std::hypot(app.moviePlayer->Root().matrix.a, app.moviePlayer->Root().matrix.b));
    if (app.host)  // host screens (Options, Dress-Up) carry their own key-help rows
        walk(app.host->player->Root(), std::hypot(app.host->player->Root().matrix.a, app.host->player->Root().matrix.b));
}

// One movie frame: timeline, onEnterFrame/intervals, delayed sound events. While a host screen runs, it takes the
// place of the flow movie (which stays paused in its state).
void MovieFrame(App& app) {
    const float dt = 1.0f / std::max(1.0f, app.movie->frameRate);
    if (app.bgPlayer) app.bgPlayer->Advance();
    if (app.host) {
        app.host->player->Advance();
        app.host->vm->Tick(dt);
        if (app.host->dressUp) app.host->dressUp->Frame();
        if (app.host->options) app.host->options->Frame();
        if (app.host->closing) {  // closed from inside a movie callback: torn down here, outside the VM
            std::printf("ui host screen %s closed\n", app.host->scene.c_str());
            app.host.reset();
            app.keyHelpBase.clear();  // keyed by instance pointer: the host's instances are gone
            if (app.flow) app.flow->Return();
        }
    } else {
        app.moviePlayer->Advance();
        app.movieVm->Tick(dt);
        if (app.flow) app.flow->Frame(dt);
        if (app.result) app.result->Frame(dt);
        if (app.select) app.select->Frame();
    }
    if (app.dialog) {
        app.dialog->player->Advance();
        app.dialog->vm->Tick(dt);
        if (app.dialog->closing) {  // answered: tear down outside the VM, then continue the flow
            auto d = std::move(app.dialog);
            std::printf("ui dialog closed: %s\n", d->yes ? "yes" : "no");
            if (d->done) d->done(d->yes);
        }
    }
    ApplyKeyHelpAdjust(app);
    if (app.movieAudio) app.movieAudio->Update(dt);
}

// Host screens on other original movies (MenuFlow::openScreen). vsc_cus (Play -> Dress-Up & Power-Up) opens the
// inventory movie UI_Item_Equipment for the player's class on the save profile; the Dress-Up hub (custom.sgfx),
// stats panel and mannequin are not wired yet, so this is the hub's equip-slot entry reached directly (INTERIM).
std::unique_ptr<SgfxMovie> LoadMovieSpec(const fs::path& dataDir, const std::string& spec,
                                         std::map<std::string, DdsImage>& atlases);

// Applies saved / changed options that the running process can honour: the BGM / SE / voice volumes (0..10 ->
// gain) on the movie audio. Brightness, camera reverse and HUD apply in matches (read from the save at start).
void ApplySetting(App& app, const std::string& key, double v) {
    if (!app.movieAudio) return;
    const float gain = float(std::clamp(v / 10.0, 0.0, 2.0));  // slider 0..20, 10 = unity (ASSUMED)
    if (key == "BGMVolume") app.movieAudio->SetGroupGain("BGM", gain);
    else if (key == "SEVolume") app.movieAudio->SetGroupGain("Se", gain);
    else if (key == "voiceVolume") app.movieAudio->SetGroupGain("Voice", gain);
}

bool OpenTutorialScreen(App& app);

// Dress-Up item thumbnails: a character part model (BuildFighter's archive rule: cmet/chat -> cful.bres, the model
// is the id with its last digit 0, the texture is the id's own .dds) rendered alone, framed from its bounds
// (INFERRED: the native thumbnail camera is not recovered), into the host's atlas as img://item_<id>_<w>x<h>.
std::string ItemThumbnail(App& app, App::HostScreen& h, const std::string& id, uint32_t w, uint32_t hgt) {
    const std::string url = "img://item_" + id + "_" + std::to_string(w) + "x" + std::to_string(hgt);
    if (h.atlases.count(url)) return url;
    struct Loaded { size_t mesh; float lo[3], hi[3]; };
    static std::map<std::string, Loaded> loaded;
    static std::vector<std::unique_ptr<DdsImage>> keep;  // the renderer keeps texture pointers
    auto it = loaded.find(id);
    if (it == loaded.end()) {
        if (id.size() < 5) return "";
        const std::string pre = id.substr(0, 4);
        const std::string file = pre == "cmet" || pre == "chat" ? "cful" : pre == "ceye" || pre == "cmou" ? "cmon" : pre;
        try {
            static std::map<std::string, Bres> archives;  // one decode per archive (cwea.bres holds every weapon)
            auto ar = archives.find(file);
            if (ar == archives.end()) ar = archives.emplace(file, LoadBres(app.args.dataDir / "character" / (file + ".bres"))).first;
            const Bres& b = ar->second;
            const BresEntry* e = b.Find(id.substr(0, id.size() - 1) + "0.rrm");
            const BresEntry* tex = b.Find(id + ".dds");
            if (!e || !tex) return "";
            Model m = ParseRrm(e->data);
            keep.push_back(std::make_unique<DdsImage>(ParseDds(tex->data)));
            Loaded l{app.renderer.AddModel(m, std::vector<const DdsImage*>(m.materials.size(), keep.back().get())), {}, {}};
            app.renderer.SetMeshVisible(l.mesh, false);
            for (int k = 0; k < 3; ++k) l.lo[k] = m.boundsMin[k], l.hi[k] = m.boundsMax[k];
            it = loaded.emplace(id, l).first;
        } catch (const std::exception& ex) {
            std::printf("dressup: thumbnail %s failed: %s\n", id.c_str(), ex.what());
            return "";
        }
    }
    const Loaded& l = it->second;
    const DirectX::XMFLOAT3 centre{(l.lo[0] + l.hi[0]) / 2, (l.lo[1] + l.hi[1]) / 2, (l.lo[2] + l.hi[2]) / 2};
    const float extent = std::max({l.hi[0] - l.lo[0], l.hi[1] - l.lo[1], l.hi[2] - l.lo[2], 1.0f});
    // The longest axis across the wide cell: models whose depth (z) exceeds their width (x) are turned 90 degrees.
    const float yaw = (l.hi[2] - l.lo[2]) > (l.hi[0] - l.lo[0]) ? 90.0f : 0.0f;
    // Items standing along y (weapons, staves) are rendered upright into a portrait image and turned 90 degrees, so
    // their long axis runs across the wide cell; others are rendered straight into it.
    const float height = std::max(l.hi[1] - l.lo[1], 1.0f);
    const float across = std::max(l.hi[0] - l.lo[0], l.hi[2] - l.lo[2]);
    DdsImage img;
    if (height > across * 1.5f && w > hgt) {
        DdsImage tall = app.renderer.RenderMeshes({l.mesh}, centre, yaw, 15, height * 2.3f, hgt, w);
        img.width = w, img.height = hgt;
        img.pixels.assign(size_t(w) * hgt * 4, 0);
        for (uint32_t y = 0; y < tall.height && y < w; ++y)        // tall: hgt wide, w high
            for (uint32_t x = 0; x < tall.width && x < hgt; ++x) {  // tip (top) to the right: (x, y) -> (y, hgt-1-x)
                const size_t src = (size_t(y) * tall.width + x) * 4, dst = (size_t(hgt - 1 - x) * w + (w - 1 - y)) * 4;
                std::memcpy(&img.pixels[dst], &tall.pixels[src], 4);
            }
    } else {
        img = app.renderer.RenderMeshes({l.mesh}, centre, yaw, 15, std::max(extent * 1.4f, height * 2.6f), w, hgt);
    }
    size_t covered = 0;
    for (size_t i = 3; i < img.pixels.size(); i += 4) covered += img.pixels[i] > 0;
    std::printf("dressup: thumbnail %s %ux%u, %zu covered pixels\n", id.c_str(), w, hgt, covered);
    if (const char* dir = std::getenv("HW_THUMB_DUMP")) {  // research: raw BGRA premultiplied, w x h
        if (FILE* f = std::fopen((std::string(dir) + "/" + id + ".bgra").c_str(), "wb")) {
            std::fwrite(img.pixels.data(), 1, img.pixels.size(), f);
            std::fclose(f);
        }
    }
    h.atlases[url] = std::move(img);
    return url;
}

bool OpenHostScreen(App& app, const std::string& scene) {
    if (scene == "vsc_tut") return OpenTutorialScreen(app);
    if (scene != "vsc_cus" && scene != "vsc_hel") return false;
    auto h = std::make_unique<App::HostScreen>();
    h->scene = scene;
    h->movie = LoadMovieSpec(app.args.dataDir, scene == "vsc_hel" ? "UI_option.bres#option.sgfx"
                                                                    : "UI_Item_Equipment.bres#Item_Equipment.sgfx",
                             h->atlases);
    h->player = std::make_unique<SgfxPlayer>(*h->movie);
    h->vm = std::make_unique<As2Vm>(*h->player);
    h->state = app.movieState;
    h->state.atlases = &h->atlases;
    App::HostScreen* hp = h.get();
    h->vm->onTrace = [](const std::string& t) { std::printf("as2 trace: %s\n", t.c_str()); };
    h->vm->onFocusLog = [](const std::string& s) { std::printf("as2 %s\n", s.c_str()); };
    h->vm->onMeasureText = [&app, hp](const SgfxInstance& inst, float& w, float& hgt) {
        auto t = hp->movie->texts.find(inst.character);
        return t != hp->movie->texts.end() &&
               Ui::MeasureText(*hp->movie, t->second, inst.textSet ? &inst.text : nullptr, hp->state, w, hgt);
    };
    h->vm->onExternal = app.movieVm->onExternal;  // ShotSe and the same logging as the flow movie
    const fs::path file = app.args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(app.args.saveFile);
    if (!h->save.Load(file, app.args.dataDir)) {
        std::printf("ui host screen %s: save profile unreadable; not opened\n", scene.c_str());
        return false;
    }
    if (scene == "vsc_hel") {  // Main Menu -> Help & Options: UI_option on the save profile's settings
        h->options = std::make_unique<OptionsScreen>(*h->vm, *h->player, h->save);
        h->options->log = [](const std::string& s) { std::printf("%s\n", s.c_str()); };
        h->options->done = [hp]() { hp->closing = true; };
        h->options->apply = [&app](const std::string& key, double v) { ApplySetting(app, key, v); };
        h->vm->RunInitActions();
        h->options->Bind();
        h->player->Start();
        h->vm->FlushLoads();
        h->options->Start();
        app.host = std::move(h);
        return true;
    }
    h->dressUp = std::make_unique<DressUpInventory>(*h->vm, *h->player, h->save, app.args.dataDir, app.args.playerClass);
    h->dressUp->log = [](const std::string& s) { std::printf("%s\n", s.c_str()); };
    h->dressUp->done = [hp]() { hp->closing = true; };
    // The 25 grid cells each load img://menu<i>x192x96 at startup (block_063, fromApp != "CS5"): a transparent
    // placeholder until iconUpdate names the cell's item.
    h->vm->onLoadMovie = [hp](SgfxInstance& inst, const std::string& url) {
        int cell = -1;
        unsigned w = 0, hh = 0;
        if (std::sscanf(url.c_str(), "img://menu%dx%ux%u", &cell, &w, &hh) != 3 || w == 0 || hh == 0) return false;
        const std::string blank = "img://item_none_" + std::to_string(w) + "x" + std::to_string(hh);
        if (!hp->atlases.count(blank)) {
            DdsImage img;
            img.width = w, img.height = hh;
            img.pixels.assign(size_t(w) * hh * 4, 0);
            if (std::getenv("HW_THUMB_DEBUG"))  // research: a translucent red cell image, to see where it lands
                for (size_t i = 0; i < img.pixels.size(); i += 4) {  // 16-row stripes: red green blue yellow magenta cyan
                    static const uint8_t kBgr[6][3] = {{0, 0, 220}, {0, 220, 0}, {220, 0, 0}, {0, 220, 220}, {220, 0, 220}, {220, 220, 0}};
                    const auto& c = kBgr[((i / 4) / w / 16) % 6];
                    img.pixels[i] = c[0], img.pixels[i + 1] = c[1], img.pixels[i + 2] = c[2], img.pixels[i + 3] = 255;
                }
            hp->atlases[blank] = std::move(img);
        }
        // Shown at half the requested pixel size: a 96 px wide image spans the 125-unit cell from its left edge
        // (measured with a two-colour test image), so "x192x96" is a double-resolution texture for a 96 x 48 slot.
        inst.loadedImage = blank, inst.loadedW = int(w) * 10, inst.loadedH = int(hh) * 10;
        hp->menuCells[cell] = {&inst, w, hh};
        std::printf("dressup: cell image %d -> %s\n", cell, inst.Path().c_str());
        return true;
    };
    h->dressUp->preview = [&app, hp](const std::string& cls, const std::map<std::string, std::string>& equip) {
        std::string key = "preview:" + cls;
        for (const auto& [slot, id] : equip) key += "|" + slot + "=" + id;
        if (key == hp->previewKey) return;
        try {
            if (!hp->previewGame) {
                hp->previewGame = std::make_unique<Game>();
                hp->previewGame->InitPreview(app.renderer, app.args.dataDir);
            }
            hp->previewImage = hp->previewGame->LoadoutPreview(cls, equip, 512, 512);
            hp->previewKey = key;
            size_t covered = 0;
            for (size_t i = 3; i < hp->previewImage.pixels.size(); i += 4) covered += hp->previewImage.pixels[i] > 0;
            std::printf("dressup: preview %s %zu covered pixels\n", key.c_str(), covered);
        } catch (const std::exception& ex) {
            std::printf("dressup: preview failed: %s\n", ex.what());
        }
    };
    h->dressUp->icon = [&app, hp](int cell, const std::string& model) {
        auto c = hp->menuCells.find(cell);
        if (c == hp->menuCells.end()) return;
        // The stored clip must still be in the movie (a re-attached cell re-registers through onLoadMovie).
        std::function<bool(const SgfxInstance&)> holds = [&](const SgfxInstance& n) {
            if (&n == c->second.inst) return true;
            for (const auto& [depth, child] : n.children)
                if (child && holds(*child)) return true;
            return false;
        };
        if (!holds(hp->player->Root())) {
            hp->menuCells.erase(c);
            return;
        }
        auto& [inst, w, hh] = c->second;
        const std::string url = model.empty() ? "" : ItemThumbnail(app, *hp, model, w, hh);
        inst->loadedImage = url.empty() ? "img://item_none_" + std::to_string(w) + "x" + std::to_string(hh) : url;
        // The movie keeps every cell's dummy hidden (Slot.configUI) and never shows it; the thumbnails appear in the
        // original, so the native iconUpdate shows the cell's image clip when it holds an item (INFERRED: done from
        // C++ through the GFx API, invisible to the movie's scripts).
        inst->visible = !url.empty() || std::getenv("HW_THUMB_DEBUG");
    };
    h->vm->RunInitActions();
    h->dressUp->Bind();  // root callbacks before the first frame: the tab clips request their data on load
    h->player->Start();
    h->vm->FlushLoads();
    h->dressUp->Start();
    app.host = std::move(h);
    return true;
}

// The original's dialog layer over the menus: UI_dialog/dialog.sgfx run as an overlay, its own
// Gemini.MultiDialog.showDialog(root, "Dialog", Yes/No param, message) laying the dialog out (centred, frame sized to
// the text, as checked against the clone). `done(yes)` runs once the dialog's close event reports the choice.
bool ShowDialog(App& app, const std::string& message, std::function<void(bool yes)> done) {
    auto d = std::make_unique<App::DialogOverlay>();
    try {
        d->movie = LoadMovieSpec(app.args.dataDir, "UI_dialog.bres#dialog.sgfx", d->atlases);
    } catch (const std::exception& e) {
        std::printf("ui dialog unavailable: %s\n", e.what());
        return false;
    }
    d->player = std::make_unique<SgfxPlayer>(*d->movie);
    d->vm = std::make_unique<As2Vm>(*d->player);
    d->state = app.movieState;
    d->state.atlases = &d->atlases;
    d->done = std::move(done);
    App::DialogOverlay* dp = d.get();
    d->vm->onTrace = [](const std::string& t) { std::printf("as2 trace: %s\n", t.c_str()); };
    d->vm->onMeasureText = [dp](const SgfxInstance& inst, float& w, float& h) {
        auto t = dp->movie->texts.find(inst.character);
        return t != dp->movie->texts.end() &&
               Ui::MeasureText(*dp->movie, t->second, inst.textSet ? &inst.text : nullptr, dp->state, w, h);
    };
    d->vm->onExternal = app.movieVm->onExternal;  // ShotSe -> the same sounds and logs
    const As2Value root = As2Value::Obj(d->vm->ClipObject(d->player->Root()));
    d->vm->Set(root, "fromApp", As2Value::Str("WINDOWS"));  // not the authoring sample
    d->vm->RunInitActions();
    d->player->Start();
    d->vm->FlushLoads();
    As2Vm& vm = *d->vm;
    const As2Value md = vm.Get(vm.Get(As2Value::Obj(vm.global()), "Gemini"), "MultiDialog");
    const As2Value param = vm.CallMethod(md, "createButtonYesNoParam", {});
    if (param.IsObject()) vm.Set(param, "defaultFocus", As2Value::Num(0));  // Yes focused, as in the clone
    const As2Value dlg = vm.CallMethod(md, "showDialog", {root, As2Value::Str("Dialog"), param, As2Value::Str(message)});
    if (!dlg.IsObject()) {
        std::printf("ui dialog %s: not shown\n", message.c_str());
        return false;
    }
    As2Ref listener = vm.NewObject();
    listener->props["callback"] = As2Value::Obj(vm.NewNative([dp](As2Vm& v, const As2Value&, const std::vector<As2Value>& e) {
        dp->yes = !e.empty() && v.ToString(v.Get(e[0], "data")) == "yes";
        dp->closing = true;  // answered: the overlay is torn down after this frame, outside the VM
        return As2Value{};
    }));
    vm.CallMethod(dlg, "addEventListener", {As2Value::Str("close"), As2Value::Obj(listener), As2Value::Str("callback")});
    std::printf("ui dialog %s\n", message.c_str());
    app.dialog = std::move(d);
    return true;
}

// The PC Tutorial screen (docs/NATIVE_UI_REQUESTS_1_5.md section 4): UI_menu/campaign.sgfx on its tutorial frame
// (root label c5 places the `tutorial` clip; INFERRED: the native's root-frame step is not in the handoff), then the
// recovered sequence SceneStart("tutorial_mission"), setMissionSelectParam rows, refleshTutorialSelectScreen,
// setFocusTutorialButton. Rows are 1-based on screen (setMissionSelectParam index 1 is the first button, as
// rendered): the three cam_TUTORIAL_01 lessons (TXCMT00001..3, help TXCMT00011..13); lessons after the first are
// locked ($TXMCT00015) until the save records a clear (the condition helper is not recovered: INFERRED from the
// clone account's view), then Back. Lesson 1 runs cam_TUTORIAL_01 CM:mission00.nut on sligB in the match child.
void LaunchTutorial(App& app) {
    std::string args = " --play --audio --play-mission campaign/default/cam_TUTORIAL_01.bres --opponents 0 --allies 0";
    if (!app.args.flowMatchArgs.empty()) args += " " + app.args.flowMatchArgs;
    if (!app.args.saveFile.empty()) args += " --save-file \"" + app.args.saveFile + "\"";
    std::printf("ui launch tutorial mission00 (sligB)%s\n", args.c_str());
    if (!app.args.screenshot.empty()) return;  // headless runs record the request only
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    app.matchResult = fs::path(tmp) / ("hwrt_result_" + std::to_string(GetCurrentProcessId()) + ".json");
    std::error_code ec;
    fs::remove(app.matchResult, ec);
    const fs::path stage = app.args.dataDir / "stage" / "mini" / "sligB.bres";
    if (!StartChild(app, L"\"" + stage.wstring() + L"\" --data \"" + app.args.dataDir.wstring() + L"\"" +
                             std::wstring(args.begin(), args.end()) + L" --result-file \"" + app.matchResult.wstring() + L"\""))
        return;
    app.matchStage = 1;
    app.matchStageFile = "sligB";
    if (app.movieAudio) app.movieAudio->StopAll();
    ShowWindow(app.hwnd, SW_HIDE);
}

bool OpenTutorialScreen(App& app) {
    auto h = std::make_unique<App::HostScreen>();
    h->scene = "vsc_tut";
    h->movie = LoadMovieSpec(app.args.dataDir, "UI_menu.bres#campaign.sgfx", h->atlases);
    h->player = std::make_unique<SgfxPlayer>(*h->movie);
    h->vm = std::make_unique<As2Vm>(*h->player);
    h->state = app.movieState;
    h->state.atlases = &h->atlases;
    App::HostScreen* hp = h.get();
    h->vm->onTrace = [](const std::string& t) { std::printf("as2 trace: %s\n", t.c_str()); };
    h->vm->onMeasureText = [hp](const SgfxInstance& inst, float& w, float& hgt) {
        auto t = hp->movie->texts.find(inst.character);
        return t != hp->movie->texts.end() &&
               Ui::MeasureText(*hp->movie, t->second, inst.textSet ? &inst.text : nullptr, hp->state, w, hgt);
    };
    h->vm->onExternal = app.movieVm->onExternal;
    h->vm->RunInitActions();
    h->player->Start();
    h->vm->FlushLoads();
    for (int i = 0; i < 2; ++i) h->player->Advance(), h->vm->Tick(1.0f / 60);
    As2Vm& vm = *h->vm;
    const As2Value root = As2Value::Obj(vm.ClipObject(h->player->Root()));
    auto call = [&](const std::string& fn, std::vector<As2Value> a) {
        vm.CallMethod(root, fn, a);
        std::string s;
        for (const auto& v : a) s += (s.empty() ? "" : ", ") + vm.ToString(v);
        std::printf("ui tutorial call %s(%s)\n", fn.c_str(), s.c_str());
    };
    call("gotoAndStop", {As2Value::Str("c5")});
    for (int i = 0; i < 2; ++i) h->player->Advance(), h->vm->Tick(1.0f / 60);
    call("SceneStart", {As2Value::Str("tutorial_mission")});
    SaveProfile save;
    const fs::path file = app.args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(app.args.saveFile);
    int cleared = 0;
    if (save.Load(file, app.args.dataDir)) cleared = int(save.settings["tutorialCleared"]);
    static const char* const kName[] = {"$TXCMT00001", "$TXCMT00002", "$TXCMT00003"};
    static const char* const kHelp[] = {"$TXCMT00011", "$TXCMT00012", "$TXCMT00013"};
    for (int i = 0; i < 3; ++i) {
        const bool open = i == 0 || i <= cleared;  // index 0 bypasses the condition check (recovered)
        call("setMissionSelectParam", {As2Value::Num(i + 1), As2Value::Str(open ? kName[i] : "$TXMCT00015"),
                                       As2Value::Str(open ? kHelp[i] : "$TXMCT00015"), As2Value::Str(""),
                                       As2Value::Str(""), As2Value::Num(0), As2Value::Num(i < cleared ? 1 : 0)});
    }
    call("refleshTutorialSelectScreen", {});
    call("setFocusTutorialButton", {As2Value::Num(1)});
    call("setupKeyHelpButton", {});
    call("setupMouseButton", {});
    h->onKey = [&app, hp, cleared](int code) {
        As2Vm& v = *hp->vm;
        const As2Value r = As2Value::Obj(v.ClipObject(hp->player->Root()));
        auto se = [&](int id) { if (app.flow && app.flow->playSe) app.flow->playSe(id); };
        constexpr int kRows = 4;  // three lessons, then Back
        if (code == 38 || code == 40) {
            hp->cursor = (hp->cursor - 1 + (code == 40 ? 1 : kRows - 1)) % kRows + 1;
            v.CallMethod(r, "setFocusTutorialButton", {As2Value::Num(hp->cursor)});
            std::printf("ui tutorial focus %d\n", hp->cursor);
            se(0);  // SE_SYS_MOVE_CURSOR
            return true;
        }
        const bool accept = code == 13 || code == 32 || code == 96, cancel = code == 27 || code == 8 || code == 97;
        if (cancel || (accept && hp->cursor == kRows)) {
            se(2);  // SE_SYS_CANCEL
            hp->closing = true;
            return true;
        }
        if (accept) {
            if (hp->cursor - 1 > cleared) {  // locked lesson
                std::printf("ui tutorial lesson %d is locked\n", hp->cursor);
                se(10);  // SE_SYS_ERROR1 (ASSUMED)
                return true;
            }
            se(1);  // SE_SYS_OK
            if (hp->cursor == 1) LaunchTutorial(app);
            else std::printf("ui tutorial lesson %d: not rebuilt yet\n", hp->cursor);
            return true;
        }
        return false;
    };
    app.host = std::move(h);
    return true;
}

// A key transition into the movie (its Key listeners) and the screen controller, logged with the focus it produced.
void MovieKey(App& app, int code, bool down) {
    if (app.match) return;  // a match is running in its own window
    if (app.dialog) {  // a dialog over the menus takes the keys
        app.dialog->vm->KeyEvent(code, down, 0);
        if (down) {
            const SgfxInstance* f = app.dialog->vm->Focus();
            std::printf("input: %s down -> focus %s (dialog)\n", KeyName(code).c_str(), f ? f->Path().c_str() : "(none)");
        }
        return;
    }
    if (app.host) {
        if (app.host->onKey) {  // a native-side controller owns this screen's input (the movie's own listener would
                                // e.g. close the Tutorial scene on the key-up of the Enter that opened it)
            if (down && app.host->onKey(code))
                std::printf("input: %s down (host %s)\n", KeyName(code).c_str(), app.host->scene.c_str());
            return;
        }
        app.host->vm->KeyEvent(code, down, 0);
        if (down) {
            const SgfxInstance* f = app.host->vm->Focus();
            std::printf("input: %s down -> focus %s (host %s)\n", KeyName(code).c_str(), f ? f->Path().c_str() : "(none)",
                        app.host->scene.c_str());
        }
        return;
    }
    app.movieVm->KeyEvent(code, down, 0);
    if (app.flow) app.flow->Key(code, down);
    if (app.result) app.result->Key(code, down);
    if (down) {
        const SgfxInstance* f = app.movieVm->Focus();
        std::printf("input: %s down -> focus %s\n", KeyName(code).c_str(), f ? f->Path().c_str() : "(none)");
    }
}

// The menu backdrop: UI_menu_bg.bres#menu_bg.sgfx, an animated 2D scene per stage theme drawn behind the menu
// movies (the clone's castle-gate scene with the drill robot and the ram is scene 0, lightA). Its script only
// defines setBg / sound helpers and stops three timelines, so it runs on a player without a VM: ActionStop blocks
// are honoured and setBg's visibility rule is applied here. Scene index (movie setBg, root frame 1 calls setBg(0)):
// 0 lightA, 1 lightA2, 2 lightB, 3 darkA, 4 desA, 5 darkB, 6 cloA, 7 cloB, 8 desB, 9 seaA, 10 seaB, 11 lightB2,
// 12 sbabA; the revival's patch (DoAction block 4) adds 13 sforA and 14 cloC. Which scene the native picks
// (the DLL's scene setter clamps 0..12) is not traced: 0 is the movie's own default and matches the clone.
// The backdrop scene of a stage theme: stage files are s<theme><variant> (sligB = light B, sdarA = dark A) and the
// scenes are named <theme><variant> (lightB). After a match the original shows the played stage's scene: Snowman
// (sligB) -> scene 2 lightB, matching Happy Clone's return screen pixel for pixel (v3_return.png, 2026-11-02).
// -1 when no scene matches (keep the current one). Theme names other than lig/dar are as written (INFERRED).
int StageBackdropScene(const std::string& stage) {
    static const char* const kScenes[] = {"lightA", "lightA2", "lightB", "darkA", "desA", "darkB", "cloA", "cloB",
                                          "desB", "seaA", "seaB", "lightB2", "sbabA", "sforA", "cloC"};
    if (stage.size() < 5 || stage[0] != 's') return -1;
    std::string theme = stage.substr(1, 3), variant = stage.substr(4);
    if (theme == "lig") theme = "light";
    else if (theme == "dar") theme = "dark";
    else if (theme == "sba") theme = "sbab";
    else if (theme == "sfo") theme = "sfor";
    const std::string name = theme + variant;
    for (int i = 0; i < int(sizeof(kScenes) / sizeof(kScenes[0])); ++i)
        if (name == kScenes[i]) return i;
    return -1;
}

void LoadMenuBackdrop(App& app, int scene) {
    Bres b = LoadBres(app.args.dataDir / "scaleform" / "UI_menu_bg.bres");
    const BresEntry* e = b.Find("menu_bg.sgfx");
    if (!e) return;
    app.bgMovie = std::make_unique<SgfxMovie>(SgfxMovie::Parse(e->data, e->name));
    for (const auto& [id, img] : app.bgMovie->images)
        if (const BresEntry* d = b.Find(img.file); d && !app.bgAtlases.count(img.file))
            app.bgAtlases[img.file] = DecodeToBgra(ParseDds(d->data));
    app.bgState.atlases = &app.bgAtlases;
    app.bgPlayer = std::make_unique<SgfxPlayer>(*app.bgMovie);
    app.bgPlayer->onFrameActions = [](SgfxInstance& clip, const Bytes& actions) {
        if (actions.size() >= 1 && actions[0] == 0x07) clip.playing = false;  // ActionStop
    };
    app.bgPlayer->Start();
    static const char* const kScenes[] = {"lightA", "lightA2", "lightB", "darkA", "desA", "darkB", "cloA", "cloB",
                                          "desB", "seaA", "seaB", "lightB2", "sbabA", "sforA", "cloC"};
    const int n = int(sizeof(kScenes) / sizeof(kScenes[0]));
    if (scene >= n) scene = 0;
    for (int i = 0; i < n; ++i)
        if (SgfxInstance* c = app.bgPlayer->Find(kScenes[i])) c->visible = i == scene;
    std::printf("menu backdrop: UI_menu_bg scene %d (%s)\n", scene, kScenes[scene]);
}

// An original GFx movie "ARCHIVE.bres#NAME.sgfx" from Data/scaleform with its DDS files and imported symbols
// (ImportAssets: copied in from their movies, whose DDS files are decoded too).
std::unique_ptr<SgfxMovie> LoadMovieSpec(const fs::path& dataDir, const std::string& spec,
                                         std::map<std::string, DdsImage>& atlases) {
    const size_t hash = spec.find('#');
    if (hash == std::string::npos && fs::exists(spec)) {  // a loose SWF / GFX file (research and synthetic tests)
        std::ifstream in(spec, std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return std::make_unique<SgfxMovie>(SgfxMovie::Parse(data, fs::path(spec).filename().string()));
    }
    if (hash == std::string::npos) throw std::runtime_error("--movie wants ARCHIVE.bres#NAME.sgfx");
    Bres b = LoadBres(dataDir / "scaleform" / spec.substr(0, hash));
    const BresEntry* e = b.Find(spec.substr(hash + 1));
    if (!e) throw std::runtime_error("movie not found: " + spec);
    auto movie = std::make_unique<SgfxMovie>(SgfxMovie::Parse(e->data, e->name));
    for (const auto& [id, img] : movie->images)
        if (const BresEntry* d = b.Find(img.file); d && !atlases.count(img.file)) atlases[img.file] = DecodeToBgra(ParseDds(d->data));
    const std::string hostArchive = spec.substr(0, hash);
    const SgfxLinkResult link = LinkImports(*movie, [&](const std::string& url, SgfxMovie& out, std::string& archive) {
        const auto [arc, entry] = ImportLocation(url, hostArchive);
        const fs::path p = dataDir / "scaleform" / arc;
        if (!fs::exists(p)) return false;
        Bres src = LoadBres(p);
        const BresEntry* se = src.Find(entry);
        if (!se) return false;
        out = SgfxMovie::Parse(se->data, se->name);
        archive = arc;
        return true;
    });
    for (const auto& [arc, file] : link.images) {  // keyed "archive:file" (sgfx_link.cpp)
        const std::string key = arc + ":" + file;
        if (atlases.count(key)) continue;
        Bres src = LoadBres(dataDir / "scaleform" / arc);
        if (const BresEntry* d = src.Find(file)) atlases[key] = DecodeToBgra(ParseDds(d->data));
    }
    for (const auto& s : link.linked) std::printf("movie import %s\n", s.c_str());
    for (const auto& s : link.missing) std::printf("movie import MISSING %s\n", s.c_str());
    return movie;
}

// One HUD frame: the match snapshot into the original HUD movie, then the movie advances.
// Respawn / class select in the match (docs/NATIVE_UI_REQUESTS_1_5.md section 5): UI_Select on the live snapshot.
// job / set -> class: PlayerClassSetting's two styles per jobType (Warrior / Berserker, Cleric / Engineer, Mage /
// Sylph); the chara jobFrame_ uses the jobType.
int JobOf(const std::string& cls) {
    return cls == "cleric" || cls == "engineer" ? 1 : cls == "mage" || cls == "sylph" ? 2 : 0;
}

SelectData MatchSelectData(const Game::SelectSnapshot& g) {
    SelectData d;
    d.gameTime = g.seconds, d.respawnTime = g.respawnTimer;  // the death screen counts it down, then class select
    d.murderer = g.murderer, d.job = JobOf(g.cls);
    for (const auto& c : g.charas) {
        SelectChara sc;
        sc.name = c.name, sc.team = c.friendly ? 0 : 1, sc.job = JobOf(c.cls), sc.level = c.level, sc.alive = c.alive;
        sc.self = c.self, sc.bot = c.bot, sc.kills = c.kills, sc.deaths = c.deaths, sc.x = c.u, sc.y = c.v;
        d.charas.push_back(sc);
    }
    for (const auto& b : g.buildings) {
        SelectTower t{b.tag, b.team, b.u, b.v, b.number};
        (b.castle ? d.castles : d.towers).push_back(t);
    }
    return d;
}

void OpenMatchSelect(App& app, bool firstSortie) {
    auto o = std::make_unique<App::SelectOverlay>();
    o->movie = LoadMovieSpec(app.args.dataDir, "UI_Select.bres#Select.sgfx", o->atlases);
    o->player = std::make_unique<SgfxPlayer>(*o->movie);
    o->vm = std::make_unique<As2Vm>(*o->player);
    o->state = app.movieState;
    o->state.atlases = &o->atlases;
    o->state.glyphAlias = KeyboardGlyphs();
    App::SelectOverlay* op = o.get();
    o->vm->onMeasureText = [op](const SgfxInstance& inst, float& w, float& hgt) {
        auto t = op->movie->texts.find(inst.character);
        return t != op->movie->texts.end() &&
               Ui::MeasureText(*op->movie, t->second, inst.textSet ? &inst.text : nullptr, op->state, w, hgt);
    };
    o->vm->onTrace = [](const std::string& t) { if (std::getenv("HW_SELECT_TRACE")) std::printf("as2 trace: %s\n", t.c_str()); };
    o->vm->RunInitActions();
    o->screen = std::make_unique<SelectScreen>(*o->vm, *o->player);
    o->screen->log = [](const std::string& s) {
        if (s.find("sortie") != std::string::npos || s.find("missing") != std::string::npos) std::printf("%s\n", s.c_str());
    };
    o->screen->done = [op](const std::string& how, int job, int set, const std::string& tag) {
        static const char* const kClass[3][2] = {{"warrior", "berserker"}, {"cleric", "engineer"}, {"mage", "sylph"}};
        op->cls = kClass[std::clamp(job, 0, 2)][std::clamp(set, 0, 1)];
        op->tag = tag;
        op->closing = true;  // applied outside the VM (HandleMatchSelect)
        (void)how;
    };
    // img://minimap_ (the map panel's _image.loadMovie): the stage minimap, a 434 px square at the clip origin,
    // when the stage's map mapping is established (the HUD's rule); otherwise the panel stays empty.
    o->vm->onLoadMovie = [&app, op](SgfxInstance& inst, const std::string& url) {
        if (url != "img://minimap_" || app.stageMinimap.width == 0) return false;
        op->atlases[url] = app.stageMinimap;
        inst.loadedImage = url, inst.loadedW = inst.loadedH = 434 * 20;
        return true;
    };
    // img://class_<cls>: the class preview (Game::ClassPreview), rendered on request.
    o->screen->renderModel = [&app, op](int job, int set) {
        static const char* const kClass[3][2] = {{"warrior", "berserker"}, {"cleric", "engineer"}, {"mage", "sylph"}};
        const std::string cls = kClass[std::clamp(job, 0, 2)][std::clamp(set, 0, 1)];
        const std::string url = "img://class_" + cls;
        if (!op->atlases.count(url)) {
            DdsImage img = app.game->ClassPreview(cls, 512, 512);
            if (img.width == 0) return std::string();
            size_t covered = 0;
            for (size_t i = 3; i < img.pixels.size(); i += 4) covered += img.pixels[i] > 0;
            std::printf("select preview %s: %ux%u, %zu covered pixels\n", cls.c_str(), img.width, img.height, covered);
            op->atlases[url] = std::move(img);
        }
        return url;
    };
    const auto oldLoad = o->vm->onLoadMovie;
    o->vm->onLoadMovie = [&app, op, oldLoad](SgfxInstance& inst, const std::string& url) {
        if (url.rfind("img://class_", 0) == 0 && op->atlases.count(url)) {
            if (std::getenv("HW_SELECT_TRACE")) std::printf("select loadMovie %s into %s\n", url.c_str(), inst.Path().c_str());
            inst.loadedImage = url, inst.loadedW = inst.loadedH = 512 * 20;  // 512 px: the clip sits at (-256, -228) from the panel centre
            return true;
        }
        return oldLoad && oldLoad(inst, url);
    };
    SelectData data = MatchSelectData(app.game->Select());
    if (!data.murderer.empty()) {  // TXHDT00001 "Killed by [Player0GamerTag]..."
        std::wstring line = app.strings.Get("TXHDT00001");
        const std::wstring tag = L"[Player0GamerTag]", who(data.murderer.begin(), data.murderer.end());
        if (const size_t p = line.find(tag); p != std::wstring::npos) line.replace(p, tag.size(), who);
        data.telop.assign(line.begin(), line.end());
    }
    o->screen->Bind(data);
    o->player->Start();
    o->vm->FlushLoads();
    for (int i = 0; i < 2; ++i) o->player->Advance(), o->vm->Tick(1.0f / 60);
    o->screen->Start(firstSortie);
    app.game->HoldPlayerRespawn(true);
    app.matchSelect = std::move(o);
    std::printf("select open (%s)\n", firstSortie ? "first sortie" : "respawn");
}

// Once per frame in a match: opens the screen when the player has died, feeds the live timer, applies the sortie.
void MatchSelectFrame(App& app, float dt) {
    if (!app.game || !app.hudMovie) return;  // the original screens only (--hud text keeps the text menu)
    if (!app.matchSelect) {
        if (app.game->PlayerDead() && !app.matchSelectSent) OpenMatchSelect(app, false);
        if (!app.game->PlayerDead()) app.matchSelectSent = false;
        return;
    }
    App::SelectOverlay& o = *app.matchSelect;
    const Game::SelectSnapshot g = app.game->Select();
    o.screen->SetLive(g.seconds, g.respawnTimer);
    o.player->Advance();
    o.vm->Tick(dt);
    o.screen->Frame();
    if (o.closing) {
        const bool ok = app.game->SortiePlayer(o.cls, o.tag);
        std::printf("select closed: %s as %s at %s%s\n", ok ? "sortie" : "refused", o.cls.c_str(), o.tag.c_str(),
                    ok ? "" : " (kept the current choice)");
        if (!ok) app.game->SortiePlayer("", "");
        app.matchSelect.reset();
        app.matchSelectSent = true;
    }
}

// The mission's dialog documents (Data/json/docs/dialogDocs.json): per document pageNum_ pages of textId_ (text key),
// viewType_ (the movie's drawType 1..7), picIndex1_ / picIndex2_ (picture frames). The movie's own flow, read from
// its code: setDocParam(keyHelp, textId, drawType, pic1, pic2, isKey) + refreshScreen per page, startCampaignDialog
// opens it, closeScene closes it. The speaker's 3D portrait (profile_ / animation_ / camera fields) is not drawn.
void OpenMatchDoc(App& app, const std::string& doc) {
    auto o = std::make_unique<App::DocOverlay>();
    o->doc = doc;
    const Json d = LoadJson(app.args.dataDir / "json" / "docs" / "dialogDocs.json");
    const Json* entry = nullptr;
    for (const auto& [k, root] : d.Members())
        for (const auto& [name, v] : root.Members())
            if (name == doc) entry = &v;
    if (!entry) {
        for (const auto& [k, root] : d.Members())
            for (const auto& [sect, sv] : root.Members())
                if (sv[doc].IsObject()) entry = &sv[doc];
    }
    if (entry) {
        const int n = int((*entry)["pageNum_"].Number(0));
        for (int i = 0; i < n; ++i) {
            auto at = [&](const char* key) {
                const auto& items = (*entry)[key].Items();
                if (size_t(i) >= items.size()) return std::string("1");
                const Json& v = items[size_t(i)];
                return v.type() == Json::Type::String ? v.String() : std::to_string(int(v.Number(1)));
            };
            o->pages.push_back({at("textId_"), at("viewType_"), at("picIndex1_"), at("picIndex2_")});
        }
    }
    if (o->pages.empty()) {
        std::printf("dialog %s: no pages in dialogDocs.json; closed\n", doc.c_str());
        app.game->CloseMissionDialog();
        return;
    }
    o->movie = LoadMovieSpec(app.args.dataDir, "UI_tutorial.bres#tutorial.sgfx", o->atlases);
    o->player = std::make_unique<SgfxPlayer>(*o->movie);
    o->vm = std::make_unique<As2Vm>(*o->player);
    o->state = app.movieState;
    o->state.atlases = &o->atlases;
    o->state.glyphAlias = KeyboardGlyphs();
    App::DocOverlay* op = o.get();
    o->vm->onMeasureText = [op](const SgfxInstance& inst, float& w, float& hgt) {
        auto t = op->movie->texts.find(inst.character);
        return t != op->movie->texts.end() && Ui::MeasureText(*op->movie, t->second, inst.textSet ? &inst.text : nullptr, op->state, w, hgt);
    };
    o->vm->RunInitActions();
    o->player->Start();
    o->vm->FlushLoads();
    for (int i = 0; i < 3; ++i) o->player->Advance(), o->vm->Tick(1.0f / 60);
    app.matchDoc = std::move(o);
    auto show = [&app](size_t i) {
        App::DocOverlay& d = *app.matchDoc;
        const auto& pg = d.pages[i];
        const As2Value root = As2Value::Obj(d.vm->ClipObject(d.player->Root()));
        d.vm->CallMethod(root, "setDocParam", {As2Value::Str("#TXKAB00001"), As2Value::Str(pg[0]), As2Value::Num(std::atof(pg[1].c_str())),
                                               As2Value::Num(std::atof(pg[2].c_str())), As2Value::Num(std::atof(pg[3].c_str())), As2Value::Bool(false)});
        if (i == 0) d.vm->CallMethod(root, "startCampaignDialog", {});
        d.vm->CallMethod(root, "refreshScreen", {});
        std::printf("dialog %s page %zu/%zu %s\n", d.doc.c_str(), i + 1, d.pages.size(), pg[0].c_str());
    };
    show(0);
    app.matchDocShow = show;
}

// Advance (Enter / Space / A): the next page, or close after the last.
void AdvanceMatchDoc(App& app) {
    if (!app.matchDoc || app.matchDoc->closing >= 0) return;
    App::DocOverlay& d = *app.matchDoc;
    if (d.page + 1 < d.pages.size()) {
        d.shown = 0;
        app.matchDocShow(++d.page);
        return;
    }
    d.vm->CallMethod(As2Value::Obj(d.vm->ClipObject(d.player->Root())), "closeScene", {});
    d.closing = 0.4f;  // the closing animation, then the script sees the dialog closed
}

void MatchDocFrame(App& app, float dt) {
    if (!app.game) return;
    if (!app.matchDoc) {
        if (!app.game->MissionDialog().empty()) OpenMatchDoc(app, app.game->MissionDialog());
        return;
    }
    App::DocOverlay& d = *app.matchDoc;
    d.player->Advance();
    d.vm->Tick(dt);
    d.shown += dt;
    if (app.args.autoDialogs && d.closing < 0 && d.shown >= 1.0f) AdvanceMatchDoc(app);  // headless runs
    if (d.closing >= 0 && (d.closing -= dt) < 0) {
        std::printf("dialog %s closed\n", d.doc.c_str());
        app.matchDoc.reset();
        app.game->CloseMissionDialog();
    }
}

void HudFrame(App& app, float dt) {
    if (!app.hudMovie || !app.game) return;
    const Game::HudSnapshot s = app.game->Hud();
    HudValues v;
    v.hp = s.hp, v.hpMax = s.hpMax, v.ap = s.ap, v.apMax = s.apMax, v.exp = s.exp, v.level = s.level;
    v.seconds = s.seconds, v.alive = s.alive;
    for (int i = 0; i < 6; ++i) v.levelExp[i] = s.levelExp[i];
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 3; ++i) v.skill[c][i] = s.skill[c][i], v.ready[c][i] = s.ready[c][i];
    for (int c = 0; c < 3; ++c) v.selected[c] = s.selected[c];
    v.cls = app.game->Select().cls;
    v.result = app.game->MatchResultForPlayer();
    {  // key help prompt (HUD.HelpTxt): the action text and the key bound to its input (editable bindings)
        std::string field;
        const std::string key = app.game->PlayerPrompt(field);
        if (!key.empty()) {
            const std::wstring w = app.game->Text(key);
            std::string utf8;
            for (wchar_t c : w) {
                if (c < 0x80) utf8 += char(c);
                else if (c < 0x800) utf8 += char(0xC0 | (c >> 6)), utf8 += char(0x80 | (c & 0x3F));
                else utf8 += char(0xE0 | (c >> 12)), utf8 += char(0x80 | ((c >> 6) & 0x3F)), utf8 += char(0x80 | (c & 0x3F));
            }
            const int code = app.keys.Code(field.c_str());
            std::string name = (code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') ? std::string(1, char(code)) : KeyName(code);
            for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
            v.promptText = utf8, v.promptKey = name;
        }
    }
    {  // the player-centred, heading-rotated minimap (camera forward up); span = image fraction across the circle
        const auto [cu, cv] = app.game->MinimapCentre();
        const float fu = -std::sin(app.camera.yaw), fv = std::cos(app.camera.yaw);  // camera forward in map u / v
        const float angle = -1.5707963f - std::atan2(fv, fu);
        static const float baseSpan = std::getenv("HW_MINIMAP_SPAN") ? float(std::atof(std::getenv("HW_MINIMAP_SPAN"))) : 0.17f;  // fitted to the clone (v3_match_06): castle wall ~76 px
        // Original zoom (Codex HUD_GAPS_RECOVERY, BDAB51 / BD7F80): table 1, 2, 4, 8, 16 with indices +5AC / +5B0 both
        // 0 by default, zoomRatio = table[a] / table[b] scaling the map matrix. The index switching (camera mode) is
        // not recovered, so the ratio stays at the default 1x; a larger ratio shows a smaller part of the map.
        static constexpr float kZoomTable[5] = {1, 2, 4, 8, 16};
        const int zoomA = 0, zoomB = 0;
        const float span = baseSpan / (kZoomTable[zoomA] / kZoomTable[zoomB]);
        app.renderer.ui().SetMinimapView(cu, cv, angle, span);
        v.mapAngle = angle;
        // Arrow: the player's facing (world x / z = sin h / cos h, as camera forward with yaw = -h) through the same
        // rotation; degrees clockwise from screen up.
        const float h = app.game->PlayerHeading(), du = std::sin(h), dv = std::cos(h);
        const float sx = du * std::cos(angle) - dv * std::sin(angle), sy = du * std::sin(angle) + dv * std::cos(angle);
        v.arrowAngle = std::atan2(sx, -sy) * 57.29578f;
        v.towers = app.game->TowerStates();
        if (app.stageMinimap.width) {  // the map inside the HUD movie (our separate minimap off)
            v.mapImage = "minimap", v.mapW = float(app.stageMinimap.width), v.mapH = float(app.stageMinimap.height);
            v.mapU = cu, v.mapV = cv, v.mapSpan = span;
            for (const auto& ic : app.game->MapIcons()) v.icons.push_back({ic.symbol, ic.u, ic.v, ic.castle});
        }
    }
    app.hudMovie->hud->Update(v, dt);
    // HUD display events (Codex 6E77D0 / BBB730): code 4 = battle start -> descriptor 6 (95 / 96 or 109 / 110 only
    // under special global flags not set here), text TXEVM00010. The descriptor's display asset is not drawn yet.
    for (int code : app.game->TakeHudEvents()) {
        std::printf("hud event: code %d -> display descriptor %d (TXEVM00010)\n", code, code == 4 ? 6 : code == 5 ? 7 : -1);
        if (code == 4) app.hudMovie->hud->BattleStart();
    }
    // Message log (Codex BD38D0 / BD4130, HUD_GAPS_RECOVERY): the five newest records, newest first, while the
    // accumulated text stays strictly under 0x1000 characters; no age filter (records leave by displacement).
    const auto& lines = app.game->LogLines();
    if (lines.size() != app.hudLogCount) {
        app.hudLogCount = lines.size();
        std::vector<std::wstring> picked;
        size_t budget = 0;
        for (size_t i = lines.size(); i-- > 0 && picked.size() < 5;) {
            if (budget + lines[i].size() >= 0x1000) break;
            budget += lines[i].size();
            picked.push_back(lines[i]);
        }
        std::wstring text;
        for (auto it = picked.rbegin(); it != picked.rend(); ++it) text += (text.empty() ? L"" : L"\n") + *it;
        std::string u(size_t(WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), nullptr, 0, nullptr, nullptr)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), u.data(), int(u.size()), nullptr, nullptr);
        app.hudMovie->hud->SetLog(u);
        if (!lines.empty()) std::printf("hud killlog: %s\n", u.substr(u.rfind('\n') == std::string::npos ? 0 : u.rfind('\n') + 1).c_str());
    }
    app.hudMovie->player->Advance();
    app.hudMovie->vm->Tick(dt);
}

// What every original-movie view shares: key glyphs (UI_keyhelp2), the game fonts (Font_<lang>), key bindings and
// [token] expansion, $CUSTOMIZE_nn resolution and the keyboard glyph aliases. Used by the menus and the match HUD.
// Effective key bindings: compiled + table (KeyBindings::Load), then the account layer from the save profile
// (settings "bind.<field>"); with none saved, the Happy Clone account's bindings (user decision 2026-11-03).
void LoadBindings(App& app) {
    app.keys.Load(app.args.dataDir);
    std::map<std::string, int> account;
    SaveProfile save;
    const fs::path file = app.args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(app.args.saveFile);
    if (save.Load(file, app.args.dataDir))
        for (const auto& [key, v] : save.settings)
            if (key.rfind("bind.", 0) == 0) account[key.substr(5)] = int(v);
    if (account.empty()) account = KeyBindings::CloneAccountDefaults();
    app.keys.ApplyAccount(account);
}

void PrepareMovieState(App& app) {
    // Key glyphs for <img src='button_*'> in translated text: the exported symbols of UI_keyhelp2/keyhelp2.sgfx.
    try {
        Bres kb = LoadBres(app.args.dataDir / "scaleform" / "UI_keyhelp2.bres");
        if (const BresEntry* ke = kb.Find("keyhelp2.sgfx")) {
            app.glyphMovie = std::make_unique<SgfxMovie>(SgfxMovie::Parse(ke->data, ke->name));
            for (const auto& [id, img] : app.glyphMovie->images)
                if (const BresEntry* d = kb.Find(img.file)) app.glyphAtlases[img.file] = DecodeToBgra(ParseDds(d->data));
            app.movieState.glyphs = app.glyphMovie.get();
            app.movieState.glyphAtlases = &app.glyphAtlases;
        }
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "key glyphs: %s\n", ex.what());
    }
    // Fonts: Font_<lang>.sgfx holds the full glyph sets of FOT-ComicReggae Std B and FOT-Rowdy Std EB, the fonts
    // behind gfxfontlib's $CommicRaggae / $GeminiNewFont (DefineFont3 names). "ch" uses Font_ch.
    try {
        const std::string fontLang = app.args.lang.empty() ? "en" : app.args.lang;
        const std::string fontArc = "Font_" + fontLang + ".bres";
        if (fs::exists(app.args.dataDir / "scaleform" / fontArc)) {
            Bres fb = LoadBres(app.args.dataDir / "scaleform" / fontArc);
            if (const BresEntry* fe = fb.Find("Font_" + fontLang + ".sgfx")) {
                app.fontMovie = std::make_unique<SgfxMovie>(SgfxMovie::Parse(fe->data, fe->name));
                for (const auto& [id, f] : app.fontMovie->fonts) {
                    app.fontLibrary[f.name] = &f;
                    std::printf("font %s: %zu glyphs\n", f.name.c_str(), f.glyphs.size());
                }
                app.movieState.fontLibrary = &app.fontLibrary;
            }
        }
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "fonts: %s\n", ex.what());
    }
    LoadBindings(app);
    app.movieState.expand = [&app](const std::wstring& s) { return app.keys.Expand(s, app.strings); };
    app.movieState.translate = [&app](const std::string& key, std::wstring& out) {
        return app.keys.CustomizeText(key, app.strings, out);
    };
    // Keyboard key caps unless a pad is connected (switched live); --pad-glyphs forces the pad buttons (checks).
    app.movieState.glyphAlias = app.args.padGlyphs ? std::map<std::string, std::string>{} : KeyboardGlyphs();
}

void LoadUi(App& app) {
    if (app.args.ui == "movie") {
        // An original GFx movie from Data/scaleform, drawn by sgfx_draw.cpp, with its ActionScript.
        app.movie = LoadMovieSpec(app.args.dataDir, app.args.movie, app.movieAtlases);
        PrepareMovieState(app);
        app.movieState.atlases = &app.movieAtlases;
        LoadLanguage(app, app.args.lang);
        app.movieState.strings = &app.strings;
        if (app.args.movieTree >= 0) {  // instances placed at any frame of each timeline, with sprite labels
            const SgfxMovie& m = *app.movie;
            std::function<void(const SgfxSprite&, const std::string&, int)> tree = [&](const SgfxSprite& s,
                                                                                     const std::string& path, int level) {
                std::set<std::pair<int, uint16_t>> seen;
                for (size_t f = 0; f < s.frames.size(); ++f)
                    for (const auto& op : s.frames[f].ops) {
                        if (!op.hasChar || !seen.insert({op.depth, op.character}).second) continue;
                        const std::string name = op.hasName ? op.name : "";
                        const std::string full = name.empty() ? path : (path.empty() ? name : path + "." + name);
                        auto sp = m.sprites.find(op.character);
                        const char* kind = sp != m.sprites.end() ? "sprite" : m.shapes.count(op.character) ? "shape"
                                          : m.texts.count(op.character) ? "text" : "other";
                        if (std::getenv("HW_TREE_SHAPES") && sp == m.sprites.end()) {  // research: shapes and masks
                            std::string fills;
                            if (auto sh = m.shapes.find(op.character); sh != m.shapes.end())
                                for (const SgfxFill& fl : sh->second.fills) {
                                    if (fl.kind != SgfxFill::Kind::Bitmap) continue;
                                    std::string file = "?";
                                    uint16_t img = fl.bitmap;
                                    if (auto si = m.subImages.find(fl.bitmap); si != m.subImages.end()) img = si->second.image;
                                    if (auto im = m.images.find(img); im != m.images.end()) file = im->second.file;
                                    fills += " bmp " + std::to_string(fl.bitmap) + "=" + file + (fl.clipped ? "" : " repeat");
                                }
                            std::printf("%*s%s %u, frame %zu, depth %d%s%s%s\n", level * 2, "", kind, op.character, f,
                                        op.depth, op.hasClip ? (" clip " + std::to_string(op.clipDepth)).c_str() : "",
                                        op.blend > 1 ? (" blend " + std::to_string(op.blend)).c_str() : "", fills.c_str());
                        }
                        if (!name.empty() || sp != m.sprites.end()) {
                            std::string labels;
                            if (sp != m.sprites.end())
                                for (const auto& [l, fr] : sp->second.labels) labels += " " + l + "@" + std::to_string(fr);
                            std::printf("%*s%s [%s %u, frame %zu, depth %d, %zu frames]%s\n", level * 2, "",
                                        name.empty() ? "(unnamed)" : full.c_str(), kind, op.character, f, op.depth,
                                        sp != m.sprites.end() ? sp->second.frames.size() : 0,
                                        (labels + (op.blend > 1 ? " blend " + std::to_string(op.blend) : std::string())).c_str());
                        }
                        if (sp != m.sprites.end() && level < app.args.movieTree) tree(sp->second, full, level + 1);
                    }
            };
            tree(m.root, "", 0);
            std::exit(0);
        }
        app.moviePlayer = std::make_unique<SgfxPlayer>(*app.movie);
        app.movieVm = std::make_unique<As2Vm>(*app.moviePlayer);
        app.movieVm->onTrace = [](const std::string& t) { std::printf("as2 trace: %s\n", t.c_str()); };
        if (app.args.screenshot.empty() || app.args.audio) {
            try {
                app.movieAudio = std::make_unique<Audio>(app.args.dataDir);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "movie audio: %s\n", e.what());
            }
        }
        app.movieVm->onFocusLog = [](const std::string& s) { std::printf("as2 %s\n", s.c_str()); };
        app.movieVm->onMeasureText = [&app](const SgfxInstance& inst, float& w, float& h) {
            auto t = app.movie->texts.find(inst.character);
            return t != app.movie->texts.end() &&
                   Ui::MeasureText(*app.movie, t->second, inst.textSet ? &inst.text : nullptr, app.movieState, w, h);
        };
        app.movieVm->onExternal = [&app](const std::string& name, const std::vector<As2Value>& a) {
            std::string args;
            for (const auto& v : a) args += (args.empty() ? "" : ", ") + app.movieVm->ToString(v);
            if (name == "ShotSe" && a.size() >= 2) {  // (SceneName, SE_SYS id): native table RVA 0x13A1CD0
                const int id = int(app.movieVm->ToNumber(a[1]));
                const char* cue = SystemSeCue(id);
                std::printf("as2 external: ShotSe(%s) -> %s %s\n", args.c_str(), SystemSeName(id) ? SystemSeName(id) : "?",
                            cue ? cue : "(none)");
                if (cue && app.movieAudio) app.movieAudio->PlayCue(cue);
                return As2Value{};
            }
            std::printf("as2 external: %s(%s)\n", name.c_str(), args.c_str());
            // Stage-list pager (mouse wheel / pager clicks): hsRequestPage -> SetParam(SceneName, "hsPage", page).
            if (name == "SetParam" && a.size() >= 3 && app.movieVm->ToString(a[1]) == "hsPage" && app.flow)
                app.flow->SetPage(int(app.movieVm->ToNumber(a[2])));
            return As2Value{};
        };
        app.movieVm->RunInitActions();
        if (!app.args.selectScreen.empty()) {  // proxies attach after the classes exist, before the movie asks for data
            app.select = std::make_unique<SelectScreen>(*app.movieVm, *app.moviePlayer);
            app.select->log = [](const std::string& s) { std::printf("%s\n", s.c_str()); };
            app.select->done = [](const std::string& how, int job, int set, const std::string& tag) {
                std::printf("select done: %s job %d set %d tower %s\n", how.c_str(), job, set, tag.c_str());
            };
            SelectData d;
            d.gameTime = 600, d.respawnTime = app.args.selectScreen == "first" ? 15 : 8;
            d.charas = {{"Player", 0, 0, 1, true, true, false}, {"Ricardo.", 0, 1, 2, true, false, true},
                        {"Josh.", 0, 2, 1, true, false, true}, {"Ryo.", 1, 0, 3, true, false, true},
                        {"Daniel.", 1, 1, 1, false, false, true}};
            if (app.args.selectScreen != "first") d.murderer = "Ryo.";
            d.towers = {{"tower1", 0, 0.4f, 0.6f, 1}, {"tower2", 1, 0.6f, 0.3f, 2}};
            d.castles = {{"castleW", 0, 0.5f, 0.85f}, {"castleB", 1, 0.5f, 0.15f}};
            app.select->Bind(d);
        }
        app.moviePlayer->Start();
        app.movieVm->FlushLoads();
        if (app.args.flow && app.args.menuBg >= 0) LoadMenuBackdrop(app, app.args.menuBg);
        if (app.args.flow) {
            app.flow = std::make_unique<MenuFlow>(*app.movieVm, *app.moviePlayer, app.args.dataDir);
            app.flow->log = [](const std::string& s) { std::printf("%s\n", s.c_str()); };
            app.flow->strings = &app.strings;
            {  // saved options volumes apply to the menu's sounds from the start
                SaveProfile save;
                const fs::path file = app.args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(app.args.saveFile);
                if (save.Load(file, app.args.dataDir))
                    for (const char* k : {"BGMVolume", "SEVolume", "voiceVolume"}) ApplySetting(app, k, save.settings[k]);
            }
            app.flow->openScreen = [&app](const std::string& scene) {
                try {
                    return OpenHostScreen(app, scene);
                } catch (const std::exception& e) {
                    std::printf("ui host screen %s failed: %s\n", scene.c_str(), e.what());
                    return false;
                }
            };
            if (!app.args.menuContent.empty() && !app.flow->LoadContent(app.args.menuContent))
                std::printf("menu content: cannot read %s\n", app.args.menuContent.c_str());
            if (app.args.keyHelpAdjust != 0)
                std::printf("key-help adjust: %+g movie units (%s; measured approximation, not recovered)\n",
                            app.args.keyHelpAdjust, app.args.profile.empty() ? "--keyhelp-adjust" : "profile clone");
            app.flow->playSe = [&app](int id) {
                const char* cue = SystemSeCue(id);
                std::printf("ui se %s %s\n", SystemSeName(id) ? SystemSeName(id) : "?", cue ? cue : "(none)");
                if (cue && app.movieAudio) app.movieAudio->PlayCue(cue);
            };
            app.flow->launch = [&app](const StageEntry& s, int difficulty) { LaunchSkirmish(app, s, difficulty); };
            app.flow->confirm = [&app](const std::string& message, std::function<void(bool)> done) {
                return ShowDialog(app, message, std::move(done));
            };
            {  // the tutorial prompt is shown until the save profile records the tutorial as done
                SaveProfile save;
                const fs::path file = app.args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(app.args.saveFile);
                if (save.Load(file, app.args.dataDir)) app.flow->tutorialDone = save.settings["tutorialDone"] != 0;
            }
            app.flow->Start(app.args.flowScene);
        }
        if (app.args.resultScreen) {
            app.result = std::make_unique<ResultScreen>(*app.movieVm, *app.moviePlayer);
            app.result->log = [](const std::string& s) { std::printf("%s\n", s.c_str()); };
            app.result->playSe = [&app](int id) {
                const char* cue = SystemSeCue(id);
                std::printf("ui se %s %s\n", SystemSeName(id) ? SystemSeName(id) : "?", cue ? cue : "(none)");
                if (cue && app.movieAudio) app.movieAudio->PlayCue(cue);
            };
            app.result->done = [&app]() {
                if (app.args.screenshot.empty() && app.hwnd) PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
            };
            if (!app.result->Load(app.args.resultFile)) std::printf("result: cannot read %s\n", app.args.resultFile.string().c_str());
            ClaimMatchRewards(app.args);  // local rewards into the offline save, once per match (rebuild policy)
            app.result->Start();
        }
        if (app.args.movieFrame > 0) app.moviePlayer->GotoFrame(app.moviePlayer->Root(), app.args.movieFrame, false);
        for (const auto& s : app.args.movieFrames) {  // path=frame or path=label; the clip then plays on
            const size_t eq = s.find('=');
            if (eq == std::string::npos) continue;
            SgfxInstance* clip = app.moviePlayer->Find(s.substr(0, eq));
            if (!clip) {
                std::printf("movie: no instance %s\n", s.substr(0, eq).c_str());
                continue;
            }
            const std::string v = s.substr(eq + 1);
            if (!v.empty() && std::isdigit(static_cast<unsigned char>(v[0]))) app.moviePlayer->GotoFrame(*clip, std::stoi(v), false);
            else if (!app.moviePlayer->GotoLabel(*clip, v, false)) std::printf("movie: no label %s\n", v.c_str());
        }
        if (app.select) app.select->Start(app.args.selectScreen == "first");
        for (const std::string& c : app.args.movieCalls) {  // path.func(arg, ...); args: numbers or text
            const size_t open = c.find('('), close = c.rfind(')');
            if (open == std::string::npos || close == std::string::npos) continue;
            std::string target = c.substr(0, open), fn = target;
            As2Value obj = As2Value::Obj(app.movieVm->ClipObject(app.moviePlayer->Root()));
            if (const size_t dot = target.rfind('.'); dot != std::string::npos) {
                SgfxInstance* inst = app.moviePlayer->Find(target.substr(0, dot));
                if (inst) obj = As2Value::Obj(app.movieVm->ClipObject(*inst));
                fn = target.substr(dot + 1);
            }
            std::vector<As2Value> args;
            std::string list = c.substr(open + 1, close - open - 1);
            for (size_t pos = 0; pos < list.size();) {
                size_t comma = list.find(',', pos);
                std::string a = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
                while (!a.empty() && a.front() == ' ') a.erase(a.begin());
                char* end = nullptr;
                const double num = std::strtod(a.c_str(), &end);
                if (!a.empty() && end && *end == 0) args.push_back(As2Value::Num(num));
                else if (a == "true" || a == "false") args.push_back(As2Value::Bool(a == "true"));
                else args.push_back(As2Value::Str(a.size() >= 2 && a.front() == '\'' ? a.substr(1, a.size() - 2) : a));
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
            As2Value r = app.movieVm->CallMethod(obj, fn, args);
            std::printf("movie call %s -> %s\n", c.c_str(), app.movieVm->ToString(r).c_str());
        }
        for (const std::string& path : app.args.movieShows)
            if (SgfxInstance* inst = app.moviePlayer->Find(path)) inst->visible = true;
        for (int i = 0; i < app.args.movieAdvance; ++i) MovieFrame(app);
        // Headless (--screenshot) only: in a live window LiveInput plays the script one step per frame. Running it
        // here as well played it twice: the second pass's first Enter relaunched the stage after the match + result.
        const std::vector<InputStep> startupSteps =
            app.args.screenshot.empty() ? std::vector<InputStep>{} : ParseInputScript(app.args.movieInput);
        for (const InputStep& st : startupSteps) {  // press = down, 1 frame, up, 1 frame
            if (!st.code) {
                for (int i = 0; i < st.frames; ++i) MovieFrame(app);
                continue;
            }
            MovieKey(app, st.code, true);
            MovieFrame(app);
            if (st.hold) {  // auto-repeat presses while held (host repeat timing, see ui_input.h)
                const int delay = int(0.40f * app.movie->frameRate + 0.5f);
                const int period = std::max(1, int(0.10f * app.movie->frameRate + 0.5f));
                for (int i = 1; i <= st.frames; ++i) {
                    if (i >= delay && (i - delay) % period == 0) MovieKey(app, st.code, true);
                    MovieFrame(app);
                }
            }
            MovieKey(app, st.code, false);
            MovieFrame(app);
        }
        // Scripted pad (headless): each step holds a synthetic XInput state for one frame, then releases it, through
        // PadInput::Update, the same translation the live XInput poll uses.
        std::vector<std::string> padSteps;
        if (!app.args.screenshot.empty())
            for (size_t pos = 0; pos < app.args.padInput.size();) {
                const size_t comma = std::min(app.args.padInput.find(',', pos), app.args.padInput.size());
                if (comma > pos) padSteps.push_back(app.args.padInput.substr(pos, comma - pos));
                pos = comma + 1;
            }
        if (!padSteps.empty()) {
            PadInput pad;
            const float dt = 1.0f / std::max(1.0f, app.movie->frameRate);
            for (const std::string& step : padSteps) {
                if (step.rfind("wait:", 0) == 0) {
                    for (int i = 0, n = std::atoi(step.c_str() + 5); i < n; ++i) MovieFrame(app);
                    continue;
                }
                XINPUT_GAMEPAD g;
                if (!PadStateByName(step, g)) {
                    std::printf("pad input: unknown %s\n", step.c_str());
                    continue;
                }
                const XINPUT_GAMEPAD idle = {};  // pressed for one frame, then released (pad still connected)
                for (const XINPUT_GAMEPAD* state : std::initializer_list<const XINPUT_GAMEPAD*>{&g, &idle}) {
                    for (const KeyTransition& k : pad.Update(state, dt)) {
                        std::printf("pad %s -> key %s %s\n", step.c_str(), KeyName(k.code).c_str(), k.down ? "down" : "up");
                        MovieKey(app, k.code, k.down);
                    }
                    MovieFrame(app);
                }
            }
        }
        if (!startupSteps.empty() || !padSteps.empty()) {
            const SgfxInstance* f = app.movieVm->Focus();
            std::printf("input: final focus %s\n", f ? f->Path().c_str() : "(none)");
        }
        for (const std::string& spec : app.args.movieGets) {  // dotted path from _root: movie state for logs/tests
            // "host:PATH" reads the open host screen's movie; "_global.PATH" starts at _global.
            const bool host = spec.rfind("host:", 0) == 0 && app.host;
            As2Vm& vm = host ? *app.host->vm : *app.movieVm;
            SgfxPlayer& player = host ? *app.host->player : *app.moviePlayer;
            std::string path = host ? spec.substr(5) : spec;
            As2Value v = As2Value::Obj(vm.ClipObject(player.Root()));
            if (path.rfind("_global.", 0) == 0) v = As2Value::Obj(vm.global()), path = path.substr(8);
            for (size_t pos = 0; pos <= path.size();) {
                const size_t dot = path.find('.', pos);
                v = vm.Get(v, path.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos));
                if (dot == std::string::npos) break;
                pos = dot + 1;
            }
            std::printf("movie get %s = %s\n", spec.c_str(), vm.ToString(v).c_str());
        }
        for (const std::string& key : app.args.movieStrings) {  // translated + [action] tokens expanded (UTF-8)
            if (key == "*") {  // every string: [token]s before expansion and any left after it (literal placeholders)
                size_t withTokens = 0, left = 0;
                std::map<std::wstring, std::vector<std::string>> remaining;  // token -> string keys
                auto tokens = [](const std::wstring& s) {
                    std::vector<std::wstring> v;
                    for (size_t i = s.find(L'['); i != std::wstring::npos; i = s.find(L'[', i + 1))
                        if (size_t close = s.find(L']', i); close != std::wstring::npos && close - i < 40) {
                            const std::wstring inner = s.substr(i + 1, close - i - 1);
                            // [ M ] / [ SPACE ]: the PC key-name form the expansion produces (KEYNAME_* strings)
                            if (!inner.empty() && inner.front() != L' ') v.push_back(inner);
                        }
                    return v;
                };
                const std::vector<std::string> keys = app.strings.KeysWithPrefix("");
                for (const std::string& k : keys) {
                    const std::wstring raw = app.strings.Get(k);
                    if (tokens(raw).empty()) continue;
                    ++withTokens;
                    const auto rest = tokens(app.keys.Expand(raw, app.strings));
                    if (!rest.empty()) ++left;
                    for (const std::wstring& t : rest) remaining[t].push_back(k);
                }
                std::printf("movie strings: %zu keys, %zu with [tokens], %zu with tokens left after expansion\n",
                            keys.size(), withTokens, left);
                for (auto& [t, ks] : remaining) {
                    std::string u(size_t(WideCharToMultiByte(CP_UTF8, 0, t.c_str(), int(t.size()), nullptr, 0, nullptr, nullptr)), '\0');
                    WideCharToMultiByte(CP_UTF8, 0, t.c_str(), int(t.size()), u.data(), int(u.size()), nullptr, nullptr);
                    std::sort(ks.begin(), ks.end());
                    std::string list;
                    for (size_t i = 0; i < ks.size() && i < 6; ++i) list += (i ? " " : "") + ks[i];
                    std::printf("movie strings: token [%s] left in %zu strings: %s%s\n", u.c_str(), ks.size(), list.c_str(),
                                ks.size() > 6 ? " ..." : "");
                }
                continue;
            }
            if (key.rfind("find:", 0) == 0) {  // --movie-string find:TEXT: every key whose English text contains TEXT
                const std::string needle = key.substr(5);
                for (const std::string& k : app.strings.KeysWithPrefix("")) {
                    const std::wstring w = app.strings.Get(k);
                    std::string u(size_t(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
                    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), u.data(), int(u.size()), nullptr, nullptr);
                    if (u.find(needle) != std::string::npos) std::printf("movie string find %s = %s\n", k.c_str(), u.c_str());
                }
                continue;
            }
            const std::wstring w = app.keys.Expand(app.strings.Get(key), app.strings);
            std::string u(size_t(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
            WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), u.data(), int(u.size()), nullptr, nullptr);
            std::printf("movie string %s = %s\n", key.c_str(), u.c_str());
        }
        std::printf("movie: as2 %zu errors, %zu init blocks\n", app.movieVm->errors, app.movie->initActions.size());
        if (app.host) std::printf("host %s: as2 %zu errors\n", app.host->scene.c_str(), app.host->vm->errors);
        if (app.args.movieLive >= 0) {
            std::function<void(const SgfxInstance&, int)> live = [&](const SgfxInstance& c, int level) {
                for (const auto& [d, ch] : c.children) {
                    if (ch->kind == SgfxInstance::Kind::Shape) continue;
                    std::printf("%*s%s%s [%s %u, depth %d, frame %d/%d%s, alpha %.2f]\n", level * 2, "",
                                ch->name.empty() ? "(unnamed)" : ch->name.c_str(), ch->visible ? "" : " HIDDEN",
                                ch->kind == SgfxInstance::Kind::Sprite ? "sprite" : "text", ch->character, d,
                                ch->frame + 1, ch->TotalFrames(), ch->playing ? " playing" : "", ch->cxform.mult[3]);
                    if (level < app.args.movieLive) live(*ch, level + 1);
                }
            };
            std::printf("root frame %d/%d%s\n", app.moviePlayer->Root().frame + 1, app.moviePlayer->Root().TotalFrames(),
                        app.moviePlayer->Root().playing ? " playing" : "");
            live(app.moviePlayer->Root(), 0);
            auto list = [&](const char* what, const As2Value& v) {
                std::string s;
                for (const auto& n : app.movieVm->FunctionNames(v)) s += " " + n;
                if (!s.empty()) std::printf("functions on %s:%s\n", what, s.c_str());
            };
            list("_root", As2Value::Obj(app.movieVm->ClipObject(app.moviePlayer->Root())));
            for (const auto& [d, ch] : app.moviePlayer->Root().children)
                if (!ch->name.empty()) list(ch->name.c_str(), As2Value::Obj(app.movieVm->ClipObject(*ch)));
            std::string globals;
            for (const auto& [k, v] : app.movieVm->global()->props) globals += " " + k;
            std::printf("_global:%s\n", globals.c_str());
        }
        std::printf("movie %s: stage %.0fx%.0f px, %zu frames, %zu shapes, %zu sprites, %zu texts, %zu atlases, "
                    "%zu imports\n", app.args.movie.c_str(), (app.movie->stage.xmax - app.movie->stage.xmin) / 20,
                    (app.movie->stage.ymax - app.movie->stage.ymin) / 20, app.movie->root.frames.size(),
                    app.movie->shapes.size(), app.movie->sprites.size(), app.movie->texts.size(),
                    app.movieAtlases.size(), app.movie->imports.size());
        return;
    }
    if (app.args.ui == "title") {
        // Art: the Happy Wars logo (UI_main logo.dds) over a menu stage backdrop (UI_menu_bg menu_bg_I14F.dds,
        // castle scene). Which backdrop the original title movie used is not established; the layout is new.
        Bres title = LoadBres(app.args.dataDir / "scaleform" / "UI_menu_bg.bres");
        Bres logo = LoadBres(app.args.dataDir / "scaleform" / "UI_main.bres");
        const BresEntry* bg = title.Find("menu_bg_I14F.dds");
        const BresEntry* lg = logo.Find("logo.dds");
        if (!bg || !lg) throw std::runtime_error("title art missing (menu_bg_I14F.dds / logo.dds)");
        app.renderer.ui().SetImage("title_bg", ParseDds(bg->data));
        app.renderer.ui().SetImage("logo", ParseDds(lg->data));
        LoadLanguage(app, app.args.lang);
        // Castle-war stages: gemini_stage_table entries with a mini stage file and a STAGE_<code>_A/B id.
        const Json table = LoadJson(app.args.dataDir / "json" / "stage" / "gemini_stage_table.json");
        for (const auto& [key, st] : table["JsonStageInfomationTable"]["stage_"].Members()) {
            const std::string id = st["id_"].String();
            if (id.find("EXTRA") != std::string::npos || id.find("DEBUG") != std::string::npos) continue;
            if (!fs::exists(app.args.dataDir / "stage" / "mini" / (key + ".bres"))) continue;
            std::string name = st["NameTextID"].String();
            if (!name.empty() && name[0] == '$') name.erase(0, 1);
            app.title.stages.push_back({key, app.strings.Get(name) + L" (" + std::wstring(key.begin(), key.end()) + L")"});
            if (key == "sligB") app.title.stage = int(app.title.stages.size()) - 1;
        }
        std::printf("title: %zu castle-war stages\n", app.title.stages.size());
        return;
    }
    Bres common = LoadBres(app.args.dataDir / "scaleform" / "UI_common.bres");
    const BresEntry* photo = common.Find("now_pict1.dds");
    if (!photo) throw std::runtime_error("UI_common.bres has no now_pict1.dds");
    app.renderer.ui().SetImage("photo", ParseDds(photo->data), true);
    LoadLanguage(app, app.args.lang);
    if (!app.args.tip.empty()) {
        auto it = std::find(app.tips.begin(), app.tips.end(), app.args.tip);
        if (it == app.tips.end()) throw std::runtime_error("tip not found: " + app.args.tip);
        app.tip = size_t(it - app.tips.begin());
    }
}

// A binding code as a Windows virtual key: keyboard codes are VKs; the game's mouse codes 256/512/1024/1280/1536 are
// buttons 1..5 (KEYBOARD_NATIVE_CONTRACT.md); wheel codes (1792..) cannot be held (0).
int BindingVk(int code) {
    switch (code) {
        case 256: return VK_LBUTTON;  case 512: return VK_RBUTTON;   case 1024: return VK_MBUTTON;
        case 1280: return VK_XBUTTON1; case 1536: return VK_XBUTTON2;
        default: return code > 0 && code < 256 ? code : 0;
    }
}

// Gameplay input from the effective bindings (compiled + table + account layers: the same map the Controls page,
// key help and tokens use). Held: movement, gimmick, shot (guard). Pressed edges: attack, skills, skill selection,
// gimGetOff. Window keys (respawn digits, Tab respawn cycle, debug K) still come from WndProc.
PlayInput PollInput(App& app) {
    PlayInput in = app.pendingInput;
    app.pendingInput = {};
    if (GetForegroundWindow() != app.hwnd) return in;
    auto heldCode = [](int code) { const int vk = BindingVk(code); return vk && (GetAsyncKeyState(vk) & 0x8000) != 0; };
    auto held = [&](const char* field) { return heldCode(app.keys.Code(field)); };
    auto pressed = [&](const char* field) {
        const int code = app.keys.Code(field);
        const bool now = heldCode(code), was = app.keyWasDown[code];
        app.keyWasDown[code] = now;
        return now && !was;
    };
    in.moveZ = float(held("move_front")) - float(held("move_back"));
    in.moveX = float(held("move_right")) - float(held("move_left"));
    in.gimmick = held("gimmick");
    in.guard = held("shot");  // the warrior's shot trigger guards (inferred)
    in.attack = in.attack || pressed("attack");
    if (pressed("skillA")) in.skill = 1;
    if (pressed("skillB")) in.skill = 2;
    if (pressed("teamSkill")) in.skill = 3;
    in.skillDown = held("skillA") ? 1 : held("skillB") ? 2 : held("teamSkill") ? 3 : 0;  // hold-to-aim casts
    in.specialAttack = pressed("specialAttack");  // Super Enchant Attack (F)
    static const char* const kSelect[] = {"skillA_1", "skillA_2", "skillA_3", "skillB_1", "skillB_2", "skillB_3",
                                          "skillY_1", "skillY_2", "skillY_3"};
    for (int i = 0; i < 9; ++i)
        if (pressed(kSelect[i])) in.selectSkill = i + 1;
    in.use = in.use || pressed("gimGetOff");
    if (pressed("camUp")) in.cameraZoom = 1;     // closer (clone account: X; compiled: wheel up)
    if (pressed("camDown")) in.cameraZoom = -1;  // farther (C / wheel down)
    in.voiceMacro = in.voiceMacro || pressed("voiceMacro");
    static const char* const kVoice[] = {"voiceMacro_up", "voiceMacro_left", "voiceMacro_right", "voiceMacro_down"};
    for (int i = 0; i < 4; ++i)
        if (pressed(kVoice[i])) in.vocalize = i + 1;
    in.skillSelectMode = held("skillChange");
    return in;
}

void DrawUi(App& app, float seconds) {
    if (app.args.ui == "movie" && app.movie) {
        if (app.bgPlayer) app.renderer.ui().DrawPlayer(*app.bgPlayer, app.bgState);
        if (app.host) app.renderer.ui().DrawPlayer(*app.host->player, app.host->state);
        else app.renderer.ui().DrawPlayer(*app.moviePlayer, app.movieState);
        // Dress-Up's character preview over the host movie (Item_Equipment paints its own opaque backdrop), inside the
        // right-hand band between the status panels, as the clone's set-select screen shows the 3D preview over its
        // translucent band (INFERRED placement and size).
        if (app.host && app.host->previewImage.width)
            app.renderer.ui().DrawUnderlay(*app.host->movie, app.host->previewImage, app.host->previewKey,
                                           D2D1::RectF(832 * 20, 190 * 20, 1102 * 20, 460 * 20));  // stage units are twips
        if (app.dialog) app.renderer.ui().DrawPlayer(*app.dialog->player, app.dialog->state);
        return;
    }
    if (app.args.ui == "title") {
        app.renderer.ui().DrawTitle(TitleMenu(app), L"Up/Down select   Left/Right change   Enter start   Esc quit");
    } else if (app.game) {
        if (!app.matchSelect) {  // overhead names under the HUD (projected with this frame's camera)
            std::vector<Ui::NameTag> tags;
            for (const auto& t : app.game->NameTags()) {
                Ui::NameTag n;
                if (!app.renderer.Project(t.pos, n.x, n.y)) continue;
                n.name = t.name, n.color = t.color, n.hp = t.hp;
                tags.push_back(std::move(n));
            }
            app.renderer.ui().DrawNameTags(tags);
            if (const auto m = app.game->PlayerSpellMarker(); m.on) {  // the aimed spell marker on the ground
                std::vector<D2D1_POINT_2F> ring;
                for (int i = 0; i < 40; ++i) {
                    const float a = 6.2831853f * i / 40;
                    D2D1_POINT_2F p;
                    if (app.renderer.Project({m.pos.x + std::sin(a) * m.radius, m.pos.y + 8, m.pos.z + std::cos(a) * m.radius}, p.x, p.y))
                        ring.push_back(p);
                }
                D2D1_POINT_2F c;
                if (ring.size() == 40 && app.renderer.Project({m.pos.x, m.pos.y + 8, m.pos.z}, c.x, c.y))
                    app.renderer.ui().DrawGroundMarker(ring, c, m.color);
            }
        }
        if (app.hudMovie) {  // the original HUD; ours keeps only the minimap (inside its frame) and the respawn text
            // The HUD first: its map frame has an opaque grey disc where the native draws the map, so our minimap
            // (clipped to that circle) goes on top of it.
            app.renderer.ui().DrawPlayer(*app.hudMovie->player, app.hudMovie->state);
            // While the original select screen is up it replaces our text respawn menu and covers the HUD.
            app.renderer.ui().DrawPlay(L"", app.matchSelect ? std::wstring() : app.game->CenterText(),
                                       app.game->MapMarkers());
            if (app.matchSelect) app.renderer.ui().DrawPlayer(*app.matchSelect->player, app.matchSelect->state);
            if (app.matchDoc) app.renderer.ui().DrawPlayer(*app.matchDoc->player, app.matchDoc->state);
        } else {
            app.renderer.ui().DrawPlay(app.game->Status(), app.game->CenterText(), app.game->MapMarkers());
        }
    } else if (app.args.ui == "loading") {
        // PC override: PXTIPnnnnn replaces TXTIPnnnnn where it exists (console tips name pad buttons, [A] / [RT];
        // the PC ones name keys). INFERRED from the key sets: PXTIP covers exactly the tips that mention controls.
        std::string tip = app.tips[app.tip];
        if (const std::string pc = "PXTIP" + tip.substr(5); app.strings.Find(pc)) tip = pc;
        if (app.keys.Empty()) LoadBindings(app);
        app.renderer.ui().DrawLoading(app.strings, app.lang, app.keys.Expand(app.strings.Get(tip), app.strings), seconds);
    } else if (!app.models.empty()) {
        std::string s = app.models[app.current]->name;
        if (const Clip* c = CurrentClip(app))
            s += "   " + c->name + "  frame " + std::to_string(int(app.frame) % std::max(1u, c->frames));
        app.renderer.ui().DrawStatus(std::wstring(s.begin(), s.end()));
    }
}

void ResetCamera(App& app) {
    app.camera = Camera{};
    app.camera.yaw = app.args.yaw * 3.14159265f / 180.0f;
    app.camera.pitch = app.args.pitch * 3.14159265f / 180.0f;
    app.camera.pitchFromArgs = app.args.pitchSet;
    app.camera.zoom = app.args.zoom;
    app.camera.panRight = app.args.panRight;
    app.camera.panForward = app.args.panForward;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* app = g_app;
    switch (msg) {
        case WM_SIZE:
            if (app) app->renderer.Resize(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_LBUTTONDOWN:
            if (app && app->game) return 0;  // play mode: "attack" is polled from the bindings (PollInput)
            [[fallthrough]];
        case WM_RBUTTONDOWN:  // "camRotL/R" = 512 (right button) orbits the camera
            app->dragging = true;
            app->last = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            SetCapture(hwnd);
            return 0;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            app->dragging = false;
            ReleaseCapture();
            return 0;
        case WM_MOUSEMOVE:
            if (app && app->dragging) {
                POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                app->camera.yaw -= (p.x - app->last.x) * 0.01f;
                // Options "Camera & Weapon Angle" Reverse inverts vertical look in play (INFERRED meaning of index 1).
                const float dy = (p.y - app->last.y) * 0.01f * (app->game && app->cameraReverse ? -1.0f : 1.0f);
                app->camera.pitch = std::clamp(app->camera.pitch + dy, -1.5f, 1.5f);
                app->last = p;
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (app->game) {  // matches: the camera angle type (camUp / camDown default to the wheel)
                app->pendingInput.cameraZoom = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1;
                return 0;
            }
            app->camera.zoom = std::clamp(app->camera.zoom * (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.9f : 1.1f), 0.05f, 20.0f);
            return 0;
        case WM_KEYUP:
            if (app && app->game && app->matchSelect) {
                app->matchSelect->vm->KeyEvent(int(wp), false, 0);
                return 0;
            }
            if (app->args.ui == "movie" && app->movieVm) MovieKey(*app, int(wp), false);
            return 0;
        case WM_KEYDOWN:
            if (app->args.ui == "movie" && app->movieVm) {  // Esc is the movies' cancel; close the window to quit
                MovieKey(*app, int(wp), true);
                return 0;
            }
            if (app->args.ui == "title" && TitleKey(*app, wp)) return 0;
            if (app->game && app->matchDoc) {  // a mission dialog: Enter / Space advance, other keys ignored
                if (wp == VK_RETURN || wp == VK_SPACE) AdvanceMatchDoc(*app);
                return 0;
            }
            if (app->game && app->matchSelect) {  // the select screen owns the keyboard while open
                app->matchSelect->vm->KeyEvent(int(wp), true, 0);
                return 0;
            }
            if (app->game) {  // play mode: movement keys are polled; menu keys are queued
                if (wp >= '1' && wp <= '9') app->pendingInput.selectRespawn = int(wp - '1');
                if (wp == VK_TAB) app->pendingInput.cycleRespawn = true;
                if (wp == 'K') app->pendingInput.debugDie = true;
                if (wp == 'W' || wp == 'A' || wp == 'S' || wp == 'D' || wp == 'E' || wp == 'K' || wp == VK_TAB ||
                    wp == VK_SPACE || (wp >= '1' && wp <= '9'))
                    return 0;
            }
            switch (wp) {
                case VK_ESCAPE: DestroyWindow(hwnd); break;
                case VK_LEFT: app->camera.yaw += 0.1f; break;
                case VK_RIGHT: app->camera.yaw -= 0.1f; break;
                case VK_UP: app->camera.pitch = std::min(app->camera.pitch + 0.1f, 1.5f); break;
                case VK_DOWN: app->camera.pitch = std::max(app->camera.pitch - 0.1f, -1.5f); break;
                case VK_OEM_PLUS: case VK_ADD: app->camera.zoom *= 0.9f; break;
                case VK_OEM_MINUS: case VK_SUBTRACT: app->camera.zoom *= 1.1f; break;
                case 'C': app->options.vertexColor = !app->options.vertexColor; break;
                case 'F': app->options.wireframe = !app->options.wireframe; break;
                case 'W': app->camera.panForward += 0.04f * app->camera.zoom; break;
                case 'S': app->camera.panForward -= 0.04f * app->camera.zoom; break;
                case 'A': app->camera.panRight -= 0.04f * app->camera.zoom; break;
                case 'D': app->camera.panRight += 0.04f * app->camera.zoom; break;
                case 'R': ResetCamera(*app); break;
                case VK_SPACE: app->paused = !app->paused; break;
                case 'T': if (!app->tips.empty()) app->tip = (app->tip + 1) % app->tips.size(); break;
                case 'L':
                    if (!app->args.ui.empty()) {
                        size_t i = 0;
                        while (i < std::size(kLanguages) && app->lang != kLanguages[i]) ++i;
                        try { LoadLanguage(*app, kLanguages[(i + 1) % std::size(kLanguages)]); }
                        catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); }
                    }
                    break;
                case VK_OEM_4: SelectClip(*app, app->clip + app->clips.size() - 1); break;
                case VK_OEM_6: SelectClip(*app, app->clip + 1); break;
                case 'N': case 'P':
                    app->current = (app->current + (wp == 'N' ? 1 : app->models.size() - 1)) % app->models.size();
                    try { LoadCurrent(*app); } catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); }
                    break;
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

Args ParseArgs(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + s);
            return argv[++i];
        };
        // Options handled before the long else-if chain (which is at the compiler's nesting limit).
        if (s == "--reward-policy") { a.rewardPolicy = next(); continue; }
        if (s == "--route-report") { a.routeReport = true; continue; }
        if (s == "--simulate-gimmick") { a.simulateGimmick = true; continue; }
        if (s == "--test-skill-release-at") { a.testSkillReleaseAt = std::stof(next()); continue; }
        if (s == "--test-skill-hold") { a.testSkillHold = std::stof(next()); continue; }
        if (s == "--test-enchant-ally") { a.testEnchantAlly = true; continue; }
        if (s == "--test-special-attack") { a.testSpecialAttack = true; continue; }
        if (s == "--find-text") { a.findText = next(); continue; }
        if (s == "--action-fps") { ActionRunner::FramesPerSecond = std::stof(next()); continue; }
        if (s == "--model") a.model = next();
        else if (s == "--textures") a.textureBres.push_back(next());
        else if (s == "--screenshot") a.screenshot = next();
        else if (s == "--check") a.checkDir = next();
        else if (s == "--bfbr-hashes") a.hashDir = next();
        else if (s == "--gfx-check") a.gfxCheck = true;
        else if (s == "--sgfx-check") a.sgfxCheck = true;
        else if (s == "--test-ui-controller") a.testUiController = true;
        else if (s == "--test-effect") a.testEffect = next();
        else if (s == "--script-check") a.scriptCheckDir = next();
        else if (s == "--stage-setting") a.stageSetting = true;
        else if (s == "--setting") a.settingId = std::stoi(next());
        else if (s == "--script-run") a.scriptRun = next();
        else if (s == "--mission") a.mission = next();
        else if (s == "--mission-seconds") a.missionSeconds = std::stof(next());
        else if (s == "--mission-winner") a.missionWinner = next();
        else if (s == "--mission-post") a.missionPost = next();
        else if (s == "--audio-check") a.audioCheck = true;
        else if (s == "--export-wave") {
            a.exportWave = next();
            a.exportWavePath = next();
        } else if (s == "--play-cue") a.playCue = next();
        else if (s == "--play-seconds") a.playSeconds = std::stof(next());
        else if (s == "--yaw") a.yaw = std::stof(next());
        else if (s == "--anim") a.animBres = next();
        else if (s == "--ui") a.ui = next();
        else if (s == "--movie") a.movie = next();
        else if (s == "--movie-frame") a.movieFrame = std::stoi(next());
        else if (s == "--movie-sprite") a.movieFrames.push_back(next());
        else if (s == "--movie-tree") a.movieTree = std::stoi(next());
        else if (s == "--movie-advance") a.movieAdvance = std::stoi(next());
        else if (s == "--movie-live") a.movieLive = std::stoi(next());
        else if (s == "--movie-call") a.movieCalls.push_back(next());
        else if (s == "--select-screen") a.selectScreen = next();
        else if (s == "--movie-input") a.movieInput = next();
        else if (s == "--pad-input") a.padInput = next();
        else if (s == "--flow-scene") a.flowScene = next();
        else if (s == "--menu-bg") a.menuBg = std::stoi(next());
        else if (s == "--profile") a.profile = next();
        else if (s == "--hud") a.hud = next();
        else if (s == "--keyhelp-adjust") a.keyHelpAdjust = std::stof(next()), a.keyHelpAdjustSet = true;
        else if (s == "--menu-content") a.menuContent = next();
        else if (s == "--pad-glyphs") a.padGlyphs = true;
        else if (s == "--save-file") a.saveFile = next();
        else if (s == "--equip") a.equips.push_back(next());
        else if (s == "--grant") a.grants.push_back(next());
        else if (s == "--bind") a.binds.push_back(next());
        else if (s == "--reset-bindings") a.resetBindings = true;
        else if (s == "--list-bindings") a.listBindings = true;
        else if (s == "--extract") a.extract = next(), a.extractTo = next();
        else if (s == "--result-file") a.resultFile = next();
        else if (s == "--flow-match-args") a.flowMatchArgs = next();
        else if (s == "--flow-result-args") a.flowResultArgs = next();
        else if (s == "--flow-return-shot") a.flowReturnShot = next();
        else if (s == "--movie-get") a.movieGets.push_back(next());
        else if (s == "--movie-show") a.movieShows.push_back(next());
        else if (s == "--movie-string") a.movieStrings.push_back(next());
        else if (s == "--also") a.also.push_back(next());
        else if (s == "--sky") a.sky.push_back(next());
        else if (s == "--stage") a.stage = true;
        else if (s == "--play") a.play = a.stage = true;
        else if (s == "--simulate") a.simulate = std::stof(next());
        else if (s == "--test-movers") a.testMovers = std::stof(next());
        else if (s == "--ride-mover") a.rideMover = std::stoi(next());
        else if (s == "--walk-to") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%f,%f,%f", &a.walkX, &a.walkY, &a.walkZ) != 3)
                throw std::runtime_error("bad --walk-to");
            a.walkTo = true;
        } else if (s == "--navpath") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%f,%f", &a.navX, &a.navZ) != 2) throw std::runtime_error("bad --navpath");
            a.navpath = true;
        } else if (s == "--team") {
            std::string v = next();
            if (v != "white" && v != "black") throw std::runtime_error("--team expects white or black");
            a.team = v == "white" ? Team::White : Team::Black;
        } else if (s == "--own-tower") {
            a.ownTowers.push_back(std::stoi(next()));
        } else if (s == "--hud-event") {
            a.hudEvents.push_back(std::stoi(next()));
        } else if (s == "--hud-frames") {
            a.hudFrames = std::stoi(next());
        } else if (s == "--final-yaw") {
            a.finalYaw = std::stof(next());
        } else if (s == "--countdown") {
            a.countdown = std::stof(next());
        } else if (s == "--test-build") {
            a.testBuild = std::stoi(next());
        } else if (s == "--test-menu") {
            a.testMenu = true;
        } else if (s == "--opponents") {
            a.opponents = std::stoi(next());
        } else if (s == "--class") {
            a.playerClass = next();
        } else if (s == "--bot-class") {
            a.botClass = next();
        } else if (s == "--skills") {
            std::stringstream list(next());
            for (std::string name; std::getline(list, name, ',');)
                if (!name.empty()) a.playerSkills.push_back(name);
        } else if (s == "--difficulty") {
            a.difficulty = next();
        } else if (s == "--test-build-siege") {
            a.testBuildSiege = next();
        } else if (s == "--test-regen") {
            a.testRegen = true;
        } else if (s == "--test-fall") {
            a.testFall = std::stof(next());
        } else if (s == "--probe-ground") {
            const std::string v = next();
            const size_t c = v.find(',');
            a.probeGround.push_back({std::stof(v.substr(0, c)), std::stof(v.substr(c + 1))});
        } else if (s == "--test-enchant") {
            a.testEnchant = next();
        } else if (s == "--test-skill-steer") {
            a.testSkillSteer = true;
        } else if (s == "--test-robot") {
            a.testRobot = true;
        } else if (s == "--test-place") {
            a.testPlace = next();
        } else if (s == "--test-siege-weapon") {
            a.testSiegeWeapon = next();
        } else if (s == "--test-skill") {
            a.testSkill = std::stoi(next());
        } else if (s == "--allies") {
            a.allies = std::stoi(next());
        } else if (s == "--test-match-log") {
            a.testMatchLog = std::stof(next());
        } else if (s == "--test-match") {
            a.testMatch = std::stof(next());
        } else if (s == "--opponent-near") {
            a.opponentNear = std::stof(next());
        } else if (s == "--passive-opponents") {
            a.passiveOpponents = true;
        } else if (s == "--test-attack") {
            a.testAttack = std::stof(next());
        } else if (s == "--test-shot") {
            a.testAttack = std::stof(next()), a.testShot = true;
        } else if (s == "--test-guard") {
            a.testGuard = std::stof(next());
        } else if (s == "--test-idle") {
            a.testIdle = std::stof(next());
        } else if (s == "--audio") {
            a.audio = true;
        } else if (s == "--play-mission") {
            a.playMission = next();
        } else if (s == "--no-mission") {
            a.playMission.clear();
        } else if (s == "--level") {
            a.level = std::stoi(next());
        } else if (s == "--skill-pattern") {
            a.skillPattern = next();
        } else if (s == "--test-siege") {
            a.testSiege = next();
            if (a.testSiege != "castle" && a.testSiege != "gate") throw std::runtime_error("--test-siege castle|gate");
        } else if (s == "--test-respawn") {
            a.testRespawnChoice = std::stoi(next());
        } else if (s == "--test-force-respawn") {
            std::stringstream ss(next());
            for (std::string v; std::getline(ss, v, ',');) a.testForceRespawn.push_back(std::stof(v));
            if (a.testForceRespawn.size() != 4) throw std::runtime_error("--test-force-respawn X,Y,Z,YAW");
        } else if (s == "--test-respawn-count") {
            a.testRespawnCount = std::max(1, std::stoi(next()));
        } else if (s == "--test-tutorial") {
            a.testTutorial = std::stof(next());
            a.autoDialogs = true;
        } else if (s == "--auto-dialogs") {
            a.autoDialogs = true;
        } else if (s == "--test-levelup") {
            a.testLevelUp = std::stoi(next());
        } else if (s == "--test-select") {
            a.testSelect = next();
        }
        else if (s == "--zoom") a.zoom = std::stof(next());
        else if (s == "--pan") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%f,%f", &a.panRight, &a.panForward) != 2) throw std::runtime_error("bad --pan");
        }
        else if (s == "--lang") a.lang = next();
        else if (s == "--tip") a.tip = next();
        else if (s == "--data") a.dataDir = next();
        else if (s == "--data-overlay") a.dataOverlay = next();
        else if (s == "--clip") a.clip = next();
        else if (s == "--frame") a.frame = std::stof(next());
        else if (s == "--pitch") { a.pitch = std::stof(next()); a.pitchSet = true; }
        else if (s == "--size") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%ux%u", &a.width, &a.height) != 2) throw std::runtime_error("bad --size");
        } else if (!s.empty() && s[0] != '-' && a.bres.empty()) a.bres = s;
        else throw std::runtime_error("unknown argument " + s);
    }
    if (!a.profile.empty() && a.profile != "clone") throw std::runtime_error("unknown --profile " + a.profile);
    if (a.profile == "clone" && !a.keyHelpAdjustSet) a.keyHelpAdjust = 48;  // measured at 1280x720 (approximation)
    if (a.ui == "flow") {  // the original menu flow runs on the multiplayer menu movie
        a.ui = "movie";
        a.flow = true;
        if (a.movie.empty()) a.movie = "UI_main.bres#multiplay_true.sgfx";
    }
    if (a.ui == "result") {  // the original result screen after a match
        a.ui = "movie";
        a.resultScreen = true;
        if (a.movie.empty()) a.movie = "UI_menu2.bres#result.sgfx";
    }
    if (a.bres.empty() && a.checkDir.empty() && a.hashDir.empty() && a.scriptCheckDir.empty() && a.scriptRun.empty() && a.mission.empty() && !a.listBindings && a.extract.empty() &&
        !a.audioCheck && a.exportWave.empty() && a.playCue.empty() && a.ui.empty() && !a.gfxCheck && !a.sgfxCheck &&
        !a.testUiController && a.equips.empty() && a.grants.empty() && a.binds.empty() && !a.resetBindings && a.findText.empty())
        throw std::runtime_error("usage: hwrt ASSET.bres [options] | hwrt --ui loading | hwrt --check DIR");
    return a;
}

int Check(const fs::path& dir) {
    size_t files = 0, models = 0, triangles = 0, textures = 0, failures = 0, ccps = 0, collTris = 0, navs = 0,
           navTris = 0;
    for (const auto& p : fs::recursive_directory_iterator(dir)) {
        if (p.path().extension() != ".bres") continue;
        ++files;
        try {
            Bres b = LoadBres(p.path());
            for (const auto& e : b.entries) {
                std::string ext = Lower(fs::path(e.name).extension().string());
                try {
                    if (ext == ".rrm") { triangles += ParseRrm(e.data).indices.size() / 3; ++models; }
                    else if (ext == ".dds") { ParseDds(e.data); ++textures; }
                    else if (ext == ".ccp") {
                        CollisionWorld cw;
                        cw.AddCcp(e.data);
                        collTris += cw.TriangleCount();
                        ++ccps;
                    } else if (ext == ".spd" && e.data.size() >= 4 && std::memcmp(e.data.data(), "navm", 4) == 0) {
                        NavMesh nm;
                        nm.Load(e.data);
                        navTris += nm.TriangleCount();
                        ++navs;
                    }
                } catch (const std::exception& ex) {
                    ++failures;
                    std::fprintf(stderr, "%s#%s: %s\n", p.path().string().c_str(), e.name.c_str(), ex.what());
                }
            }
        } catch (const std::exception& ex) {
            ++failures;
            std::fprintf(stderr, "%s: %s\n", p.path().string().c_str(), ex.what());
        }
    }
    std::printf("bres=%zu models=%zu triangles=%zu textures=%zu collision=%zu/%zu navmesh=%zu/%zu failures=%zu\n",
                files, models, triangles, textures, ccps, collTris, navs, navTris, failures);
    return failures ? 1 : 0;
}

// Prints "relative/path sha256 recovered" for every BFBR file below dir.
int BfbrHashes(const fs::path& dir) {
    size_t files = 0, recovered = 0, failures = 0;
    for (const auto& p : fs::recursive_directory_iterator(dir)) {
        if (!p.is_regular_file()) continue;
        Bytes raw = ReadFile(p.path());
        if (raw.size() < 4 || std::memcmp(raw.data(), "BFBR", 4) != 0) continue;
        std::string rel = fs::relative(p.path(), dir).generic_string();
        try {
            BfbrResult r = DecodeBfbr(raw);
            char hex[65];
            Sha256Hex(r.data, hex);
            std::printf("%s %s %d\n", rel.c_str(), hex, r.recoveredAdler ? 1 : 0);
            ++files;
            recovered += r.recoveredAdler;
        } catch (const std::exception& e) {
            ++failures;
            std::fprintf(stderr, "%s: %s\n", rel.c_str(), e.what());
        }
    }
    std::fprintf(stderr, "decoded=%zu recovered_adler=%zu failures=%zu\n", files, recovered, failures);
    return failures ? 1 : 0;
}

// Crash report on stdout (the flow's children share the parent's log): exception code, then each frame as
// module+offset, with function and line when a PDB is next to the exe (RelWithDebInfo builds).
LONG WINAPI CrashReport(EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD& er = *ep->ExceptionRecord;
    std::printf("crash: exception 0x%08lX at %p", er.ExceptionCode, er.ExceptionAddress);
    if (er.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er.NumberParameters >= 2)
        std::printf(" (%s %p)", er.ExceptionInformation[0] == 1 ? "write" : "read",
                    reinterpret_cast<void*>(er.ExceptionInformation[1]));
    std::printf("\n");
    HANDLE proc = GetCurrentProcess(), thread = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = ctx.Rip, sf.AddrFrame.Offset = ctx.Rbp, sf.AddrStack.Offset = ctx.Rsp;
    sf.AddrPC.Mode = sf.AddrFrame.Mode = sf.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 32 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, thread, &sf, &ctx, nullptr,
                                          SymFunctionTableAccess64, SymGetModuleBase64, nullptr) && sf.AddrPC.Offset;
         ++i) {
        const DWORD64 pc = sf.AddrPC.Offset, base = SymGetModuleBase64(proc, pc);
        char modName[MAX_PATH] = "?";
        if (base) GetModuleFileNameA(HMODULE(base), modName, MAX_PATH);
        const char* mod = std::strrchr(modName, '\\') ? std::strrchr(modName, '\\') + 1 : modName;
        alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256]{};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO), sym->MaxNameLen = 255;
        IMAGEHLP_LINE64 line{sizeof(IMAGEHLP_LINE64)};
        DWORD lineDisp = 0;
        std::printf("crash:   #%02d %s+0x%llx", i, mod, static_cast<unsigned long long>(pc - base));
        if (SymFromAddr(proc, pc, nullptr, sym)) std::printf(" %s", sym->Name);
        if (SymGetLineFromAddr64(proc, pc, &lineDisp, &line)) std::printf(" (%s:%lu)", line.FileName, line.LineNumber);
        std::printf("\n");
    }
    return EXCEPTION_CONTINUE_SEARCH;  // the process still ends with the exception code (callers see the crash)
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--test-item-formulas") {  // Codex native_checks.py cases, no data needed
        const int levels[] = {1, 2, 7, 8, 9, 10, 11, 15, 16, 30, 31, 50};
        for (int l : levels) std::printf("item-delta: %d [100 205 255 405 605] -> %d\n", l, hw::Game::ItemLevelDelta(l, 100, 205, 255, 405, 605));
        const struct { int l; float a[5]; } extra[] = {{31, {100, 100, 100, 100, 110}}, {31, {100, 100, 100, 100, 90}},
                                                       {50, {100, 205, -1, -1, -1}}, {50, {100, 205, 255, -1, -1}},
                                                       {7, {205, 100, 100, 100, 100}}};
        for (const auto& c : extra)
            std::printf("item-delta: %d [%.0f %.0f %.0f %.0f %.0f] -> %d\n", c.l, c.a[0], c.a[1], c.a[2], c.a[3], c.a[4],
                        hw::Game::ItemLevelDelta(c.l, c.a[0], c.a[1], c.a[2], c.a[3], c.a[4]));
        const struct { uint32_t seed; int l; } rolls[] = {{0, 1}, {0x12345678u, 8}, {98765, 15}};
        for (const auto& r : rolls)  // attack anchors (min 100, roll max 120, 205, 255, 405, 605)
            std::printf("item-roll: seed %u level %d -> %d\n", r.seed, r.l,
                        hw::Game::ItemStatRoll(r.seed, 100, 120) + hw::Game::ItemLevelDelta(r.l, 100, 205, 255, 405, 605));
        return 0;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // keep logs when a driver ends the process early
    SetUnhandledExceptionFilter(CrashReport);
    {  // keep 64 KB of stack for CrashReport, so a stack overflow is reported with its call stack too
        ULONG guarantee = 64 * 1024;
        SetThreadStackGuarantee(&guarantee);
    }
    try {
        App app;
        app.args = ParseArgs(argc, argv);
        if (!app.args.dataOverlay.empty()) SetDataOverlay(app.args.dataDir, app.args.dataOverlay);
        if (!app.args.checkDir.empty()) return Check(app.args.checkDir);
        if (!app.args.findText.empty()) {  // dictionary keys whose English text contains the query
                hw::StringTable st;
                st.Load(app.args.dataDir, "en");
                const std::string q = app.args.findText;
                const std::wstring wq(q.begin(), q.end());
                for (const auto& k : st.KeysWithPrefix(""))
                    if (const std::wstring* t = st.Find(k); t && t->find(wq) != std::wstring::npos) {
                        std::string narrow;
                        for (wchar_t c : *t) narrow += c < 128 ? char(c) : '?';
                        std::printf("%s = %s\n", k.c_str(), narrow.c_str());
                    }
                return 0;
            }
        if (!app.args.hashDir.empty()) return BfbrHashes(app.args.hashDir);
        if (app.args.testUiController) return RunUiControllerSelfTest() ? 1 : 0;
        if (!app.args.extract.empty()) {  // research: one archive entry to a file
            const size_t hash = app.args.extract.find('#');
            fs::path arc = app.args.extract.substr(0, hash);
            if (!fs::exists(arc)) arc = app.args.dataDir / "scaleform" / arc;
            const Bres b = LoadBres(arc);
            const BresEntry* e = hash == std::string::npos ? nullptr : b.Find(app.args.extract.substr(hash + 1));
            if (!e) {
                std::printf("extract: %s not found\n", app.args.extract.c_str());
                return 1;
            }
            std::ofstream(app.args.extractTo, std::ios::binary).write(reinterpret_cast<const char*>(e->data.data()), std::streamsize(e->data.size()));
            std::printf("extract: %zu bytes -> %s\n", e->data.size(), app.args.extractTo.c_str());
            return 0;
        }
        if (app.args.listBindings) {  // every binding field: effective key and its source layer
            const fs::path dataDir = app.args.dataDir;
            LoadLanguage(app, "en");
            LoadBindings(app);
            KeyBindings table;
            table.Load(dataDir);
            SaveProfile save;
            const fs::path file = app.args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(app.args.saveFile);
            const bool saved = save.Load(file, dataDir);
            bool savedBinds = false;
            for (const auto& [k, v] : save.settings) savedBinds = savedBinds || k.rfind("bind.", 0) == 0;
            const auto clone = KeyBindings::CloneAccountDefaults();
            std::printf("%-24s %-6s %-12s %s\n", "field", "code", "key", "source");
            for (const auto& [field, compiled] : KeyBindings::CompiledFields()) {
                const int code = app.keys.Code(field);
                const std::wstring w = KeyBindings::KeyName(code, app.strings);
                const std::string name(w.begin(), w.end());
                const char* src = saved && savedBinds && save.settings.count("bind." + field) ? "saved"
                                  : !savedBinds && clone.count(field)                         ? "clone default"
                                  : table.Code(field) != compiled                             ? "KeyboardCustomize.json"
                                                                                              : "compiled";
                std::printf("%-24s %-6d %-12s %s\n", field.c_str(), code, name.empty() ? "-" : name.c_str(), src);
            }
            return 0;
        }
        if (!app.args.equips.empty() || !app.args.grants.empty() || !app.args.binds.empty() || app.args.resetBindings) {  // save-profile edits, then run (or exit)
            const int rc = EditSave(app.args);
            if (rc || (app.args.bres.empty() && app.args.ui.empty())) return rc;
        }
        if (app.args.sgfxCheck) {
            size_t ok = 0, bad = 0, shapes = 0, sprites = 0, texts = 0, subImages = 0, actions = 0, missing = 0;
            size_t grids = 0, gridBitmap = 0;
            for (const auto& f : fs::directory_iterator(app.args.dataDir / "scaleform")) {
                if (f.path().extension() != ".bres") continue;
                Bres b = LoadBres(f.path());
                for (const auto& e : b.entries) {
                    if (e.name.size() < 5 || e.name.substr(e.name.size() - 5) != ".sgfx") continue;
                    try {
                        SgfxMovie m = SgfxMovie::Parse(e.data, e.name);
                        ++ok;
                        shapes += m.shapes.size(), sprites += m.sprites.size(), texts += m.texts.size();
                        subImages += m.subImages.size();
                        actions += m.tagCounts["DoAction"] + m.tagCounts["DoInitAction"];
                        if (const char* lm = std::getenv("HW_SGFX_LABELS"); lm && e.name == lm) {  // research: root labels
                            std::map<int, std::string> byFrame;
                            for (const auto& [label, frame] : m.root.labels) byFrame[frame] = label;
                            for (const auto& [frame, label] : byFrame) std::printf("sgfx label %s %d %s\n", lm, frame, label.c_str());
                        }
                        if (const char* find = std::getenv("HW_SGFX_FIND"))  // research: which movie holds a text
                            for (const auto& [tid, tx] : m.texts)
                                if (tx.text.find(find) != std::string::npos || tx.variable.find(find) != std::string::npos)
                                    std::printf("sgfx find %s in %s#%s text %u\n", find, f.path().filename().string().c_str(),
                                                e.name.c_str(), tid);
                        // Nine-slice coverage: grid sprites, and those whose own shapes use bitmap fills (the
                        // renderer slices shape outlines; a bitmap fill's matrix is not re-sliced).
                        for (const auto& [id, rect] : m.scalingGrids) {
                            ++grids;
                            auto sp = m.sprites.find(id);
                            if (sp == m.sprites.end()) continue;
                            bool bitmapFill = false;
                            for (const SgfxFrame& fr : sp->second.frames)
                                for (const SgfxPlace& p : fr.ops)
                                    if (auto sh = m.shapes.find(p.character); p.hasChar && sh != m.shapes.end())
                                        for (const SgfxFill& fill : sh->second.fills)
                                            bitmapFill |= fill.kind == SgfxFill::Kind::Bitmap;
                            if (bitmapFill) {
                                ++gridBitmap;
                                std::printf("sgfx %s: scaling-grid sprite %u has bitmap-filled shapes\n", e.name.c_str(), id);
                            }
                        }
                        for (const auto& [id, img] : m.images)
                            if (!b.Find(img.file) && ++missing <= 5)
                                std::printf("sgfx %s: image %s not in %s\n", e.name.c_str(), img.file.c_str(),
                                            f.path().filename().string().c_str());
                    } catch (const std::exception& ex) {
                        if (++bad <= 10) std::printf("sgfx %s: %s\n", e.name.c_str(), ex.what());
                    }
                }
            }
            std::printf("sgfx-check: %zu movies parsed, %zu failed; %zu shapes, %zu sprites, %zu text fields, "
                        "%zu sub-images, %zu action blocks; %zu images not in their archive\n",
                        ok, bad, shapes, sprites, texts, subImages, actions, missing);
            std::printf("sgfx-check: %zu scaling-grid sprites, %zu with bitmap-filled shapes\n", grids, gridBitmap);
            static const char* const kFilterNames[] = {"drop shadow", "blur", "glow", "bevel", "gradient glow",
                                                       "convolution", "colour matrix", "gradient bevel"};
            std::printf("sgfx-check: filters placed:");
            for (const auto& [id, n] : g_sgfxFilterUse)
                std::printf(" %s %zu;", id < 8 ? kFilterNames[id] : id == 100 ? "inner shadow/glow" : "?", n);
            std::printf("\n");
            return bad ? 1 : 0;
        }
        if (app.args.gfxCheck) {
            Bres b = LoadBres(app.args.dataDir / "effect" / "basic_effect.bres");
            size_t ok = 0, bad = 0, nodes = 0, emitters = 0, textured = 0, missingTex = 0;
            for (const auto& e : b.entries) {
                if (e.name.size() < 4 || e.name.substr(e.name.size() - 4) != ".gfx") continue;
                try {
                    GfxEffect fx = GfxEffect::Parse(e.data, e.name);
                    ++ok;
                    nodes += fx.nodes.size();
                    for (const auto& n : fx.nodes) {
                        if (n.kind == 2) ++emitters;
                        if (n.Has(kTextureFile)) {
                            ++textured;
                            if (!b.Find(n.cls[kTextureFile][0].s) && ++missingTex <= 3)
                                std::printf("gfx %s: texture [%s] not in the archive\n", e.name.c_str(),
                                            n.cls[kTextureFile][0].s.c_str());
                        }
                    }
                } catch (const std::exception& ex) {
                    ++bad;
                    std::printf("gfx %s: %s\n", e.name.c_str(), ex.what());
                }
            }
            std::printf("gfx-check: %zu effects parsed, %zu failed, %zu nodes, %zu emitter nodes, %zu textured, "
                        "%zu textures missing\n", ok, bad, nodes, emitters, textured, missingTex);
            return bad ? 1 : 0;
        }
        if (!app.args.scriptCheckDir.empty()) return CheckScripts(app.args.scriptCheckDir) == 0 ? 0 : 1;
        if (!app.args.scriptRun.empty()) return RunScriptFile(app.args.scriptRun, app.args.dataDir);
        if (app.args.audioCheck) return Audio(app.args.dataDir).Check() == 0 ? 0 : 1;
        if (!app.args.exportWave.empty()) return ExportWaveCommand(app.args.dataDir, app.args.exportWave, app.args.exportWavePath);
        if (!app.args.playCue.empty()) {
            Audio audio(app.args.dataDir);
            if (!audio.PlayCue(app.args.playCue)) return 1;
            for (float t = 0; t < app.args.playSeconds; t += 0.05f) {
                audio.Update(0.05f);
                Sleep(50);
            }
            return 0;
        }
        if (!app.args.mission.empty())
            return RunMissionCommand(app.args.mission, app.args.dataDir, app.args.missionSeconds, app.args.missionWinner,
                                     app.args.missionPost);
        if (app.args.stageSetting) return RunStageSettingCommand(app.args.bres, app.args.dataDir, app.args.settingId);
        if (!app.args.ui.empty() && app.args.ui != "loading" && app.args.ui != "title" && app.args.ui != "movie")
            throw std::runtime_error("unknown --ui screen (loading, title, movie)");
        if (!app.args.bres.empty()) app.bres = LoadBres(app.args.bres);
        if (app.args.stage) {
            // Every model in the stage BRES: 00_sky.rrm is the sky, the largest is framed, the rest are added.
            // (Stages name terrain, props and animated parts inconsistently.)
            const std::string path = app.args.bres.string();
            const BresEntry* largest = nullptr;
            for (const auto& e : app.bres.entries)
                if (Lower(fs::path(e.name).extension().string()) == ".rrm" && Lower(e.name) != "00_sky.rrm" &&
                    (!largest || e.data.size() > largest->data.size()))
                    largest = &e;
            if (!largest) throw std::runtime_error("stage has no models");
            app.args.model = largest->name;
            for (const auto& e : app.bres.entries) {
                if (Lower(fs::path(e.name).extension().string()) != ".rrm" || &e == largest) continue;
                (Lower(e.name) == "00_sky.rrm" ? app.args.sky : app.args.also).push_back(path + "#" + e.name);
            }
        }
        for (const auto& p : app.args.textureBres) app.textureBres.push_back(LoadBres(p));
        for (const auto& e : app.bres.entries)
            if (Lower(fs::path(e.name).extension().string()) == ".rrm") app.models.push_back(&e);
        if (app.models.empty() && app.args.ui.empty())
            throw std::runtime_error("no .rrm model in " + app.args.bres.string());
        if (!app.args.model.empty()) {
            const BresEntry* want = app.bres.Find(app.args.model);
            if (!want) throw std::runtime_error("model not found: " + app.args.model);
            for (size_t i = 0; i < app.models.size(); ++i)
                if (app.models[i] == want) app.current = i;
        }
        if (!app.args.animBres.empty()) {
            Bres motion = LoadBres(app.args.animBres);
            for (const auto& e : motion.entries) {
                if (Lower(fs::path(e.name).extension().string()) != ".rra") continue;
                Clip c = ParseClip(e.data);
                c.name = e.name;  // the inner name is always "anm.rra"
                app.clips.push_back(std::move(c));
            }
            std::printf("loaded %zu clips from %s\n", app.clips.size(), app.args.animBres.string().c_str());
        }
        g_app = &app;
        ResetCamera(app);

        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW wc = {};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"hwrt";
        RegisterClassW(&wc);
        RECT rc = {0, 0, LONG(app.args.width), LONG(app.args.height)};
        AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
        app.hwnd = CreateWindowW(L"hwrt", L"hwrt", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                 rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
        if (!app.hwnd) throw std::runtime_error("CreateWindow failed");
        app.renderer.Init(app.hwnd, app.args.width, app.args.height);
        if (!app.args.ui.empty()) LoadUi(app);
        if (!app.models.empty()) LoadCurrent(app);
        size_t clipIndex = 0;
        for (size_t i = 0; i < app.clips.size(); ++i)
            if (Lower(app.clips[i].name) == Lower(app.args.clip)) clipIndex = i;
        if (!app.args.clip.empty() && (app.clips.empty() || Lower(app.clips[clipIndex].name) != Lower(app.args.clip)))
            throw std::runtime_error("clip not found: " + app.args.clip);
        SelectClip(app, clipIndex);
        if (app.args.frame >= 0) {
            app.frame = app.args.frame;
            app.paused = true;
        }
        if (app.args.play) {
            app.game = std::make_unique<Game>();
            PlayOptions po;
            po.team = app.args.team;
            po.ownTowers = app.args.ownTowers;
            po.startCountdown = app.args.countdown;
            po.opponents = app.args.opponents;
            po.allies = app.args.allies;
            po.playerClass = app.args.playerClass;
            po.botClass = app.args.botClass;
            po.playerSkills = app.args.playerSkills;
            {  // the player's saved loadout for this class and the options settings
                SaveProfile save;
                const fs::path file = app.args.saveFile.empty() ? SaveProfile::DefaultPath() : fs::path(app.args.saveFile);
                if (save.Load(file, app.args.dataDir)) {
                    po.playerEquip = save.CatalogLoadout(app.args.playerClass);  // instance uids -> catalog ids
                    if (const auto slots = save.loadouts.find(app.args.playerClass); slots != save.loadouts.end())
                        for (const auto& [slot, uid] : slots->second)
                            if (const OwnedItem* item = save.Find(uid); item && !item->buffs.empty())
                                po.playerBuffs.emplace(slot, item->buffs);
                    po.bgmGain = float(save.settings["BGMVolume"] / 10.0), po.seGain = float(save.settings["SEVolume"] / 10.0);
                    po.voiceGain = float(save.settings["voiceVolume"] / 10.0);
                    app.cameraReverse = save.settings["cameraReverse"] != 0;
                    std::printf("play: settings BGM %.1f, SE %.1f, voice %.1f, camera reverse %d\n", po.bgmGain, po.seGain,
                                po.voiceGain, int(app.cameraReverse));
                }
            }
            po.difficulty = app.args.difficulty;
            po.opponentNear = app.args.opponentNear;
            po.passiveOpponents = app.args.passiveOpponents;
            po.level = app.args.level;
            po.skillPattern = app.args.skillPattern;
            po.mission = app.args.playMission;
            po.audio = app.args.screenshot.empty() || app.args.audio;  // headless tests stay silent unless --audio
            app.game->Init(app.renderer, app.bres, app.args.bres.stem().string(), app.args.dataDir, po);
            for (int code : app.args.hudEvents) app.game->QueueHudEvent(code);  // --hud-event N (tests)
            // Stage minimap (minimap_<stage>.dds in the stage BRES) for the HUD. The world->map transform is not in the
            // data: 64 units/px centred on the origin is verified visually only on sligB and sseaB (castle markers on
            // the drawn castles). Other stages differ (scloA's map is drawn rotated), so they get no minimap yet.
            const std::string stem = app.args.bres.stem().string();
            if (const BresEntry* mm = app.bres.Find("minimap_" + stem + ".dds"); mm && (stem == "sligB" || stem == "sseaB"))
                app.renderer.ui().SetImage("minimap", ParseDds(mm->data)), app.stageMinimap = DecodeToBgra(ParseDds(mm->data));
            else if (mm)
                std::printf("play: minimap_%s.dds present; its map transform is not established, minimap hidden\n", stem.c_str());
            if (app.keys.Empty()) LoadBindings(app);  // gameplay input reads the effective bindings
            if (app.args.hud != "text") {  // the original HUD movie (docs/HUD_NATIVE_CONTRACT.md)
                try {
                    if (app.strings.Size() == 0) LoadLanguage(app, app.args.lang.empty() ? "en" : app.args.lang);
                    if (!app.movieState.fontLibrary) PrepareMovieState(app);
                    app.movieState.strings = &app.strings;
                    auto h = std::make_unique<App::HudMovie>();
                    h->movie = LoadMovieSpec(app.args.dataDir, "UI_NewHUD.bres#HUD.sgfx", h->atlases);
                    h->player = std::make_unique<SgfxPlayer>(*h->movie);
                    h->vm = std::make_unique<As2Vm>(*h->player);
                    h->state = app.movieState;
                    h->state.atlases = &h->atlases;
                    h->state.glyphAlias = KeyboardGlyphs();
                    App::HudMovie* hp = h.get();
                    h->vm->onMeasureText = [hp](const SgfxInstance& inst, float& w, float& hgt) {
                        auto t = hp->movie->texts.find(inst.character);
                        return t != hp->movie->texts.end() &&
                               Ui::MeasureText(*hp->movie, t->second, inst.textSet ? &inst.text : nullptr, hp->state, w, hgt);
                    };
                    h->vm->RunInitActions();
                    h->player->Start();
                    h->vm->FlushLoads();
                    h->player->Advance();  // first frame placed, then the movie's own initialize()
                    h->vm->Tick(1.0f / 60);
                    h->hud = std::make_unique<OriginalHud>(*h->vm, *h->player);
                    h->hud->Start();
                    {  // learning roulette data (UI_common.json HUD_Common hud + SkillRoulette rouletteSlot_)
                        const Json ui = LoadJson(app.args.dataDir / "json" / "ui" / "UI_common.json")["JsonHUD"];
                        std::map<std::string, std::vector<std::string>> slots;
                        for (const auto& [key, slot] : ui["rouletteSlot_"].Members())
                            for (int k = 0; k < 64; ++k) {
                                const std::string item = slot["item_" + std::to_string(k) + "_"].String();
                                if (item.empty()) break;
                                slots[key].push_back(item);
                            }
                        const Json hp = ui["common_"]["hud"];
                        h->hud->SetRoulette(std::move(slots), int(hp["rouletteRollFrame_"].Number(35)),
                                            int(hp["rouletteRollFrameRand_"].Number(5)), int(hp["rouletteSlowdownFrame_"].Number(15)),
                                            float(hp["rouletteSpeedMax_"].Number(12)), float(hp["rouletteSpeedMin_"].Number(0)));
                    }
                    {  // our minimap inside the HUD's map circle: HUD + MapSet + map_map positions (stage pixels);
                        // radius 68 measured from the drawn frame (map_map has no shape bounds). Rotation / zoom of
                        // the original map are not recovered (contract: minimap bridge open).
                        As2Vm& vm = *h->vm;
                        const As2Value root = As2Value::Obj(vm.ClipObject(h->player->Root()));
                        const As2Value hud = vm.Get(root, "HUD"), set = vm.Get(hud, "MapSet"), map = vm.Get(set, "map_map");
                        const double cx = vm.ToNumber(vm.Get(hud, "_x")) + vm.ToNumber(vm.Get(set, "_x")) + vm.ToNumber(vm.Get(map, "_x"));
                        const double cy = vm.ToNumber(vm.Get(hud, "_y")) + vm.ToNumber(vm.Get(set, "_y")) + vm.ToNumber(vm.Get(map, "_y"));
                        if (std::isfinite(cx) && std::isfinite(cy)) {
                            app.renderer.ui().SetMinimapCircle(float(cx), float(cy), 68);
                            h->hud->ringX = float(cx), h->hud->ringY = float(cy), h->hud->ringR = 68;
                            if (app.stageMinimap.width) {  // the map goes inside the HUD movie (its icons on top)
                                h->atlases["minimap"] = app.stageMinimap;
                                app.renderer.ui().SetMinimapInMovie(true);
                            }
                        }
                    }
                    app.hudMovie = std::move(h);
                    std::printf("play: original HUD UI_NewHUD/HUD.sgfx\n");
                } catch (const std::exception& e) {
                    std::printf("play: original HUD unavailable (%s); text HUD\n", e.what());
                }
            }
            app.camera.zoom = app.args.zoom;
            app.game->Update(0, {}, app.camera);
            for (int i = 0; i < 20; ++i) app.game->Update(1.0f / 30, {}, app.camera);  // finish appear_respawn
            if (app.args.testMovers > 0) {
                auto dump = [&](const char* when) {
                    for (const auto& m : app.game->Movers())
                        std::printf("movers %s: %s %s on %s at (%.0f, %.0f, %.0f) heading %.0f%s\n", when, m.type.c_str(),
                                    m.tag.c_str(), m.path.c_str(), m.pos.x, m.pos.y, m.pos.z, m.heading * 57.29578f,
                                    m.waiting ? " waiting" : "");
                };
                if (app.args.rideMover >= 0) {
                    if (!app.game->DebugPlaceOnMover(size_t(app.args.rideMover))) throw std::runtime_error("no such mover");
                    for (int i = 0; i < 30; ++i) app.game->Update(1.0f / 30, {}, app.camera);  // land on the deck
                }
                dump("start");
                const auto p0 = app.game->Position();
                const bool ground0 = app.game->OnGround();
                for (float t = 0; t < app.args.testMovers; t += 1.0f / 30) app.game->Update(1.0f / 30, {}, app.camera);
                dump("end");
                for (const auto& [mesh, mat, name] : app.uvBindings) {
                    const auto uv = app.renderer.MaterialUv(mesh, mat);
                    std::printf("uv: %s (mesh %zu) offset %.3f, %.3f\n", name.c_str(), mesh, uv.x, uv.y);
                }
                const auto& p = app.game->Position();
                std::printf("movers: player (%.0f, %.0f, %.0f) %s -> (%.0f, %.0f, %.0f) %s\n", p0.x, p0.y, p0.z,
                            ground0 ? "ground" : "air", p.x, p.y, p.z, app.game->OnGround() ? "ground" : "air");
            }
            for (float t = 0; t < app.args.simulate; t += 1.0f / 30) {  // scripted run for tests
                PlayInput in;
                in.moveZ = 1;
                in.gimmick = app.args.simulateGimmick;
                app.game->Update(1.0f / 30, in, app.camera);
            }
            if (app.args.walkTo) {  // steer along navmesh waypoints using the normal controller
                auto path = app.game->Nav().Path(app.game->Position(), {app.args.walkX, app.args.walkY, app.args.walkZ});
                std::printf("walk-to: %zu waypoints, heights", path.size());
                for (size_t i = 0; i < path.size(); i += std::max<size_t>(1, path.size() / 12))
                    std::printf(" %.0f", path[i].y);
                std::printf("\n");
                size_t next = 0;
                float t = 0;
                while (next < path.size() && t < 90) {
                    const auto& p = app.game->Position();
                    float dx = path[next].x - p.x, dz = path[next].z - p.z;
                    if (std::sqrt(dx * dx + dz * dz) < 60) {
                        ++next;
                        continue;
                    }
                    app.camera.yaw = std::atan2(-dx, dz);  // forward points at the waypoint
                    PlayInput in;
                    in.moveZ = 1;
                    app.game->Update(1.0f / 30, in, app.camera);
                    t += 1.0f / 30;
                }
                const auto& p = app.game->Position();
                std::printf("walk-to: reached %zu/%zu waypoints in %.1fs, at (%.0f, %.0f, %.0f)\n", next, path.size(), t,
                            p.x, p.y, p.z);
            }
            if (app.args.navpath) {
                auto path = app.game->Nav().Path(app.game->Position(), {app.args.navX, 0, app.args.navZ});
                float len = 0;
                for (size_t i = 1; i < path.size(); ++i) {
                    float dx = path[i].x - path[i - 1].x, dy = path[i].y - path[i - 1].y, dz = path[i].z - path[i - 1].z;
                    len += std::sqrt(dx * dx + dy * dy + dz * dz);
                }
                std::printf("navpath: %zu nodes, length %.0f\n", path.size(), len);
            }
            if (app.args.simulate > 0) {
                const auto& p = app.game->Position();
                std::printf("after %.1fs: (%.0f, %.0f, %.0f) %s\n", app.args.simulate, p.x, p.y, p.z,
                            app.game->OnGround() ? "ground" : "air");
            }
            if (app.args.testBuild > 0) {
                if (!app.game->DebugPlaceAtTower(app.args.testBuild)) throw std::runtime_error("no such tower");
                for (int i = 0; i < 20; ++i) app.game->Update(1.0f / 30, {}, app.camera);
                PlayInput hold;
                hold.gimmick = true;
                float held = 0;
                while (held < 40 && app.game->Describe().find("tower" + std::to_string(app.args.testBuild)) == std::string::npos) {
                    app.game->Update(1.0f / 30, hold, app.camera);
                    held += 1.0f / 30;
                }
                std::printf("held gimmick %.1fs\n%s", held, app.game->Describe().c_str());
            }
            if (app.args.testMenu) {
                PlayInput die;
                die.debugDie = true;
                app.game->Update(1.0f / 30, die, app.camera);
                for (int i = 0; i < 60; ++i) app.game->Update(1.0f / 30, {}, app.camera);
            }
            if (!app.args.testEnchant.empty()) app.game->DebugEnchant(app.args.testEnchant);
            if (app.args.testSpecialAttack) {  // Super Enchant Attack: the key once, then 2 s for the swing to land
                for (int i = 0; i < 60; ++i) {
                    PlayInput in;
                    in.specialAttack = i == 5;
                    app.game->Update(1.0f / 30, in, app.camera);
                }
            }
            if (!app.args.testEffect.empty()) {
                app.game->DebugEffect(app.args.testEffect);
                size_t peak = 0;
                for (int i = 0; i < 5; ++i) {  // about the peak of most effects' fade-in
                    app.game->Update(1.0f / 30, {}, app.camera);
                    peak = std::max(peak, app.game->EffectSprites());
                }
                std::printf("test-effect: %s spawned %zu, peak sprites %zu\n", app.args.testEffect.c_str(),
                            app.game->EffectsSpawned(), peak);
            }
            if (app.args.testRobot) {
                app.game->DebugSpawnRobot();
                for (int i = 0; i < 8 * 30; ++i) {
                    PlayInput in;
                    in.attack = i > 60 && i % 6 == 0;
                    app.game->Update(1.0f / 30, in, app.camera);
                }
                std::printf("test-robot done\n%s", app.game->CombatState().c_str());
            }
            if (!app.args.testPlace.empty() && !app.game->DebugPlaceForSiege(app.args.testPlace))
                throw std::runtime_error("cannot place at " + app.args.testPlace);
            if (app.args.testAttack > 0) {  // attack until opponent 1 is defeated, then wait for its respawn
                float t = 0;
                while (t < app.args.testAttack && app.game->FighterAlive(1)) {
                    PlayInput in;
                    (app.args.testShot ? in.guard : in.attack) = true;
                    app.game->Update(1.0f / 30, in, app.camera);
                    t += 1.0f / 30;
                }
                std::printf("test-attack: opponent hp %.1f after %.1fs\n", app.game->Hp(1), t);
                float down = 0;
                while (!app.game->FighterAlive(1) && down < 30) {
                    app.game->Update(1.0f / 30, {}, app.camera);
                    down += 1.0f / 30;
                }
                std::printf("test-attack: opponent back after %.1fs, %zu sound cues requested\n%s", down,
                            app.game->CuesRequested(), app.game->CombatState().c_str());
                std::printf("%s\n", app.game->MissionInfo().c_str());
            }
            if (app.args.testGuard > 0 || app.args.testIdle > 0) {  // hold guard (or nothing) while the bot attacks
                const float hp0 = app.game->Hp(0);
                float t = 0;
                const float total = app.args.testGuard > 0 ? app.args.testGuard : app.args.testIdle;
                while (t < total && app.game->FighterAlive(0)) {
                    PlayInput in;
                    in.guard = app.args.testGuard > 0;
                    app.game->Update(1.0f / 30, in, app.camera);
                    t += 1.0f / 30;
                }
                for (int i = 0; i < 120 && !app.game->FighterAlive(0); ++i)  // defeated: die action, then the menu
                    app.game->Update(1.0f / 30, {}, app.camera);
                std::printf("test-defend: player hp %.1f -> %.1f in %.1fs (%s)\n%s", hp0, app.game->Hp(0), t,
                            app.args.testGuard > 0 ? "guard" : "idle", app.game->CombatState().c_str());
            }
            for (const auto& [px, pz] : app.args.probeGround) {
                float gy = 0;
                if (app.game->StageGroundAt(px, pz, gy)) std::printf("probe-ground: (%.0f, %.0f) floor %.1f\n", px, pz, gy);
                else std::printf("probe-ground: (%.0f, %.0f) no floor\n", px, pz);
                float ny = 0;  // the bots' navigation mesh (navi000.spd) at the same point
                if (app.game->Nav().HeightAt(px, pz, gy, ny)) std::printf("probe-nav: (%.0f, %.0f) floor %.1f\n", px, pz, ny);
                else std::printf("probe-nav: (%.0f, %.0f) no floor\n", px, pz);
            }
            if (app.args.testFall > 0) {
                app.game->DebugLift(app.args.testFall);
                for (int i = 0; i < 3 * 30; ++i) app.game->Update(1.0f / 30, {}, app.camera);
                std::printf("test-fall: hp %.1f\n", app.game->PlayerHp());
            }
            if (app.args.testRegen) {
                app.game->DebugWound(10, 0);
                for (int i = 0; i <= 6 * 30; ++i) {
                    if (i % 30 == 0)
                        std::printf("test-regen: t %ds hp %.1f ap %.1f\n", i / 30, app.game->PlayerHp(), app.game->PlayerAp());
                    app.game->Update(1.0f / 30, {}, app.camera);
                }
            }
            if (!app.args.testBuildSiege.empty()) {  // hold the gimmick key at a materials pile until it is built
                if (!app.game->DebugPlaceAtSiegeSite(app.args.testBuildSiege))
                    throw std::runtime_error("no unbuilt " + app.args.testBuildSiege);
                float t = 0;
                for (; t < 60; t += 1.0f / 30) {
                    PlayInput in;
                    in.gimmick = true;
                    app.game->Update(1.0f / 30, in, app.camera);
                    if (app.game->TestSiteBuilt() || (!app.game->BuildingSiege() && t > 1)) break;
                }
                std::printf("test-build-siege: held %.1fs\n", t);
                if (app.args.testBuildSiege == "Ladder") app.game->DebugClimbLadder(app.camera);
                if (app.args.testBuildSiege == "BatteringRam") {  // then ram the enemy gate for up to 20 s
                    if (!app.game->DebugRamAtGate()) throw std::runtime_error("no built ram or no gate");
                    for (float r = 0; r < 20 && !app.game->EnemyGateBroken(); r += 1.0f / 30) {
                        PlayInput in;
                        in.attack = std::fmod(r, 0.5f) < 1.0f / 30;
                        app.game->Update(1.0f / 30, in, app.camera);
                    }
                    std::printf("test-ram: enemy gate %s\n", app.game->EnemyGateBroken() ? "broken" : "standing");
                }
            }
            if (!app.args.testSiegeWeapon.empty()) {  // mount Cannon/Ballista, aim at the enemy castle, fire for 12 s
                if (!app.game->DebugMountSiege(app.args.testSiegeWeapon, app.camera.yaw))
                    throw std::runtime_error("no built " + app.args.testSiegeWeapon);
                for (float t = 0; t < 12; t += 1.0f / 30) {
                    PlayInput in;
                    in.attack = std::fmod(t, 0.25f) < 1.0f / 30;
                    app.game->Update(1.0f / 30, in, app.camera);
                }
                std::printf("test-siege-weapon done\n%s", app.game->CombatState().c_str());
            }
            if (app.args.testSkill > 0 && (app.args.testSkillReleaseAt > 0 || app.args.testSkillHold > 0)) {
                // One cast with the key held (as a player does) until the marker is the given distance out or 10 s pass
                // (a limit beyond the reach exercises the automatic cast), then released.
                bool released = false;
                for (float t = 0; t < 10 && !released; t += 1.0f / 30) {
                    PlayInput in;
                    if (t == 0) in.skill = app.args.testSkill;
                    in.skillDown = app.args.testSkill;
                    if (app.args.testSkillSteer) in.moveX = 1;
                    const float d = app.game->PlayerCursorDistance();
                    static bool seen = false;  // the marker appeared (the cast reached its loop)
                    seen = seen || d >= 0;
                    const bool byMarker = app.args.testSkillReleaseAt > 0 &&
                                          (d >= app.args.testSkillReleaseAt || (seen && d < 0) || (!seen && t > 5));
                    const bool byTime = app.args.testSkillHold > 0 && t >= app.args.testSkillHold;
                    if (byMarker || byTime) in.skillDown = 0, released = true;
                    app.game->Update(1.0f / 30, in, app.camera);
                    static bool midShot = false;  // the marker on its way out, beside --screenshot
                    if (!midShot && !app.args.screenshot.empty() && app.game->PlayerCursorDistance() >= 900) {
                        midShot = true;
                        HudFrame(app, 1.0f / 30);
                        app.renderer.Render(app.camera, app.options);
                        DrawUi(app, 0.75f);
                        app.renderer.SaveBmp(app.args.screenshot.parent_path() / "spell_marker_mid.bmp");
                        std::printf("test-skill: marker screenshot at %.0f\n", app.game->PlayerCursorDistance());
                    }
                }
                for (int i = 0; i < 180; ++i) app.game->Update(1.0f / 30, {}, app.camera);  // 6 s for lasting effects
                std::printf("test-skill done\n%s", app.game->CombatState().c_str());
            } else if (app.args.testSkill > 0) {  // press the skill key every 0.5 s for 6 s
                for (float t = 0; t < 6; t += 1.0f / 30) {
                    PlayInput in;
                    if (std::fmod(t, 0.5f) < 1.0f / 30) in.skill = app.args.testSkill;
                    if (app.args.testSkillSteer) in.moveX = 1;
                    if (DirectX::XMFLOAT3 al, pp = app.game->PlayerPosition(); app.args.testEnchantAlly && app.game->NearestAlly(al)) {
                        app.camera.yaw = std::atan2(-(al.x - pp.x), al.z - pp.z);  // camera forward at the ally, stick forward
                        in.moveZ = app.game->PlayerAction().rfind("cast_e_", 0) == 0 ? 1.0f : 0.0f;
                    }
                    app.game->Update(1.0f / 30, in, app.camera);
                }
                for (int i = 0; i < 45; ++i) app.game->Update(1.0f / 30, {}, app.camera);  // key released 1.5 s
                std::printf("test-skill done\n%s", app.game->CombatState().c_str());
            }
            if (app.args.testMatch > 0) {  // bots play the match; the player stays idle (respawn menu default)
                float t = 0, nextLog = 0;
                while (t < app.args.testMatch && !app.game->MatchOver()) {
                    app.game->Update(1.0f / 30, {}, app.camera);
                    if (app.args.autoDialogs) MatchDocFrame(app, 1.0f / 30);  // mission dialogs (headless auto-advance)
                    t += 1.0f / 30;
                    if (t >= nextLog) {
                        std::printf("test-match t=%.0f\n%s", t, app.game->CombatState().c_str());
                        nextLog += app.args.testMatchLog;
                    }
                }
                for (int i = 0; i < 30; ++i) app.game->Update(1.0f / 30, {}, app.camera);
                std::printf("test-match: %s after %.1fs\n%s%s\n", app.game->MatchOver() ? "match over" : "still running", t,
                            app.game->CombatState().c_str(), app.game->MissionInfo().c_str());
                if (!app.args.resultFile.empty() && app.game->MatchOver()) WriteResult(app);
            }
            if (!app.args.testSiege.empty()) {  // stand at the target and attack until it falls (at most 600 s)
                if (!app.game->DebugPlaceForSiege(app.args.testSiege)) throw std::runtime_error("no siege target");
                const bool castle = app.args.testSiege == "castle";
                float t = 0;
                while (t < 600 && !(castle ? app.game->MatchOver() : app.game->EnemyGateBroken())) {
                    PlayInput in;
                    in.attack = true;
                    app.game->Update(1.0f / 30, in, app.camera);
                    t += 1.0f / 30;
                }
                std::printf("test-siege: %s %s after %.1fs\n", app.args.testSiege.c_str(),
                            (castle ? app.game->MatchOver() : app.game->EnemyGateBroken()) ? "fell" : "stood", t);
                for (int i = 0; i < 30; ++i) app.game->Update(1.0f / 30, {}, app.camera);
                std::printf("%s\n", app.game->MissionInfo().c_str());
            }
            if (app.args.testTutorial > 0) {
                // TEST AUTOPILOT (not a game feature): plays a tutorial mission from its own instruction text so the
                // script can be verified end to end headless. Camera step (#TXTBA00011): turn; zoom step (00021):
                // zoom out once, then in; otherwise walk to the nearest enemy and attack, cycling skills A / B,
                // guarding now and then. Dialogs advance a page per second (--auto-dialogs).
                float t = 0, nextLog = 0;
                int zoomStep = 0, tick = 0;
                bool climbing = false;  // on a ladder (mission02 wall climb)
                bool overWall = false;  // reached the wall top: from now on make for the castle inside
                bool ramPhase = false;  // sent back after the castle (mission02 C002_15): break the gate with the ram
                DirectX::XMFLOAT3 lastPos{};
                DirectX::XMFLOAT3 lastPos2{1e9f, 0, 1e9f};
                bool breakingGate = false;  // attacking a shut enemy gate that holds the autopilot  // the player position after the previous tick (blocked test)
                float climbTop = 0;     // highest point reached on it
                std::vector<DirectX::XMFLOAT3> badLadders;  // climbs that fell back (stage geometry blocks the ramp)
                std::string lastExplain;
                // Walk along the stage navmesh (as the bots do) instead of a straight line: sligB has pits.
                std::vector<DirectX::XMFLOAT3> route;
                DirectX::XMFLOAT3 routeGoal{1e9f, 0, 1e9f};
                auto steer = [&](DirectX::XMFLOAT3 p, DirectX::XMFLOAT3 goal) {
                    if (std::hypot(goal.x - routeGoal.x, goal.z - routeGoal.z) > 300 || route.empty() || tick % 60 == 0)
                        route = app.game->Nav().Path(p, goal), routeGoal = goal;
                    while (!route.empty() && std::hypot(route.front().x - p.x, route.front().z - p.z) < 160) route.erase(route.begin());
                    const DirectX::XMFLOAT3 w = route.empty() ? goal : route.front();
                    app.camera.yaw = std::atan2(-(w.x - p.x), w.z - p.z);
                };
                while (t < app.args.testTutorial && app.game->MissionResult().empty()) {
                    PlayInput in;
                    std::optional<float> enchantAim;  // camera yaw for an enchant aimed at an ally (applied last)
                    const std::string ex = app.game->MissionExplainText();
                    if (ex != lastExplain) std::printf("autopilot: step %s\n", ex.c_str()), lastExplain = ex, zoomStep = 0;
                    ++tick;
                    if (ex == "#TXTBA00011") {
                        app.camera.yaw += 2.0f / 30;
                    } else if (ex == "#TXTBA00021") {
                        if (!app.game->MissionPaused() && tick % 20 == 0) in.cameraZoom = (zoomStep++ % 4) < 2 ? -1 : 1;  // Codex review patch
                    } else if (!app.game->MissionPaused() && app.game->MissionKeyHelp() >= 0 &&
                               app.game->MissionKeyHelp() == app.game->MissionConstant("SCR_KEY_HELP_VOICE_MACRO_01")) {
                        if (tick % 40 == 0) in.voiceMacro = true;  // open the voice macro window
                        if (tick % 40 == 20) in.vocalize = 1;      // say the first phrase
                    } else if (!app.game->MissionPaused()) {
                        // Mage lessons (mission01): the key help on screen names the control to use.
                        const int kh = app.game->MissionKeyHelp();
                        auto khIs = [&](const char* c) { return kh >= 0 && kh == app.game->MissionConstant(c); };
                        const bool mage = app.game->PlayerClass() == "mage";
                        const bool shotHelp = khIs("SCR_KEY_HELP_COMMAND_03") || khIs("SCR_KEY_HELP_SHOT_01") ||
                                              khIs("SCR_KEY_HELP_SHOT_02") || khIs("SCR_KEY_HELP_SHOT_03");
                        // Cleric heal (mission02): SKILL_05 starts the cast, SKILL_06 holds it, then it is released.
                        const bool healStep = khIs("SCR_KEY_HELP_SKILL_05") || khIs("SCR_KEY_HELP_SKILL_06") ||
                                              khIs("SCR_KEY_HELP_TRANSPORT");
                        if (khIs("SCR_KEY_HELP_TRANSPORT") && tick % 90 < 45 && tick % 5 == 0) in.skill = 3;  // cast, hold
                        if (khIs("SCR_KEY_HELP_SKILL_05") && tick % 30 == 0) in.skill = 1;
                        if (khIs("SCR_KEY_HELP_SKILL_06") && tick % 60 < 30 && tick % 5 == 0) in.skill = 1;
                        if (khIs("SCR_KEY_HELP_ENCHANT") || (mage && khIs("SCR_KEY_HELP_SKILL_06"))) {  // enchant: aim at the nearest ally in reach (else self), through the cast
                            DirectX::XMFLOAT3 al, pp = app.game->PlayerPosition();
                            if (app.game->NearestAlly(al) && std::hypot(al.x - pp.x, al.z - pp.z) < 2500) {
                                enchantAim = std::atan2(-(al.x - pp.x), al.z - pp.z);  // the cursor follows the camera
                            }
                            if (tick % 60 == 30) in.skill = 1;
                        }
                        // The Wind Blast step needs the wind enchant on (it lasts enchantDuration_ 30 s): renew it.
                        if (khIs("SCR_KEY_HELP_SHOT_02") && app.game->PlayerEnchant().empty() && tick % 60 == 0) in.skill = 1;
                        if ((khIs("SCR_KEY_HELP_COMMAND_01") || khIs("SCR_KEY_HELP_LIGHTNING_STRIKE")) && tick % 60 == 0) in.skill = 2;
                        const std::string full = app.game->PlayerAction();  // a mage shot in progress (max-shot timing)
                        const std::string act = full.substr(0, full.find(' '));  // the action name (the rest is chain state)
                        const bool shooting = act.find("fire_ball") != std::string::npos || act.find("lightning_bolt") != std::string::npos ||
                                              act.find("wind_blast") != std::string::npos || act.find("ice_shot") != std::string::npos;
                        DirectX::XMFLOAT3 e, b, tw, p = app.game->PlayerPosition();
                        bool enemy = app.game->NearestEnemy(e) && std::hypot(e.x - p.x, e.z - p.z) < 2500;
                        {  // a wall to climb (beacon up by a closed enemy gate): defenders behind it are out of reach
                            DirectX::XMFLOAT3 wb;
                            if (enemy && app.game->MissionBeacon(wb) && (climbing || wb.y > p.y + 400) && app.game->EnemyGateNear(wb, 3000) &&
                                std::hypot(e.x - p.x, e.z - p.z) > 500)
                                enemy = false;
                        }
                        DirectX::XMFLOAT3 sgp;  // an enemy siege weapon within reach and no fighter close: attack it
                        const bool siegeStep = ex.rfind("#TXTBA0025", 0) == 0 || ex.rfind("#TXTBA0026", 0) == 0;
                        if (siegeStep && app.game->NearestEnemySiege(sgp) && std::hypot(sgp.x - p.x, sgp.z - p.z) < 3000 &&
                            !(enemy && std::hypot(e.x - p.x, e.z - p.z) < 600))
                            e = sgp, enemy = true;
                        if (std::getenv("HW_TRACE_CLIMB") && p.y > 300) {
                            DirectX::XMFLOAT3 tb;
                            const bool hb = app.game->MissionBeacon(tb);
                            std::printf("autopilot-branch: y %.0f enemy %d (%.0f away) beacon %d y %.0f gate %d climbing %d\n", p.y,
                                        int(enemy), std::hypot(e.x - p.x, e.z - p.z), int(hb), hb ? tb.y : 0.0f,
                                        int(hb && app.game->EnemyGateNear(tb, 3000)), int(climbing));
                        }
                        DirectX::XMFLOAT3 gp, rp;  // the enemy gate and the battering ram (mission02 ram step)
                        bool rb = false;
                        DirectX::XMFLOAT3 ld;  // a ladder site (mission02 wall climb)
                        bool ldBuilt = false;
                        // the script warps the player back after the castle visit: the ram step follows
                        if (overWall && std::hypot(p.x - lastPos.x, p.z - lastPos.z) > 1000) overWall = false, ramPhase = true;
                        lastPos = p;
                        if (!enemy && app.game->PlayerRiding() && !ramPhase) {
                            if (tick % 30 == 0) in.use = true;  // nothing left to shoot: dismount
                        } else if (!enemy && app.game->NearestUnbuiltTower(tw) && std::hypot(tw.x - p.x, tw.z - p.z) < 450) {
                            in.gimmick = true;  // build the tower beside us
                        } else if (ramPhase && !enemy && app.game->NearestEnemyGate(gp) &&
                                   app.game->NearestSiegeOfType("BatteringRam", rp, rb)) {
                            // the ram: build it, mount it, push it to 560 from the gate (outside the gate trap) and slam
                            if (app.game->PlayerRiding()) {
                                const float gd = std::hypot(gp.x - p.x, gp.z - p.z);
                                app.camera.yaw = std::atan2(-(gp.x - p.x), gp.z - p.z);
                                if (gd > 560) in.moveZ = 1;
                                else if (tick % 20 == 0) in.attack = true;
                            } else if (std::hypot(rp.x - p.x, rp.z - p.z) > 250) {  // build 450 / mount 300 reach
                                steer(p, rp), in.moveZ = 1;
                            } else if (!rb) {
                                in.gimmick = true;
                            } else if (tick % 30 == 0) {
                                in.use = true;
                            }
                        } else if (overWall && !enemy) {  // over the enemy wall: into the castle (trap 1004)
                            for (const auto& bd : app.game->Select().buildings)
                                if (bd.castle && bd.team == 1) steer(p, {(bd.u - 0.5f) * 65536.0f, p.y, (bd.v - 0.5f) * 65536.0f});
                            in.moveZ = 1;
                        } else if (!enemy && app.game->MissionBeacon(b) && (climbing || b.y > p.y + 400) && app.game->EnemyGateNear(b, 3000) &&  // a wall by a closed enemy gate (kept while on the ladder)
                                   app.game->NearestSiegeOfType("Ladder", ld, ldBuilt, &badLadders) &&
                                   std::hypot(ld.x - p.x, ld.z - p.z) < 3000) {
                            // A beacon up on a wall (mission02): build the ladder below it, then climb it straight.
                            const float lx = ld.x - p.x, lz = ld.z - p.z, ldist = std::hypot(lx, lz);
                            if (!ldBuilt) {
                                if (ldist > 800) steer(p, ld), in.moveZ = 1;
                                else if (ldist > 150) app.camera.yaw = std::atan2(-lx, lz), in.moveZ = 1;  // straight in
                                else in.gimmick = true;
                            } else if (DirectX::XMFLOAT3 foot, top; app.game->LadderEnds(ld, foot, top) && p.y < foot.y + 590) {
                                // to the foot, then up the ladder towards its high end
                                // line up 150 out on the ladder's axis first (a side approach catches the ramp edge)
                                const float ax = foot.x - top.x, az = foot.z - top.z, al = std::max(1.0f, std::hypot(ax, az));
                                const DirectX::XMFLOAT3 lineUp{foot.x + ax / al * 150, foot.y, foot.z + az / al * 150};
                                if (std::hypot(lineUp.x - p.x, lineUp.z - p.z) < 60 && !climbing) climbing = true, climbTop = p.y;
                                climbTop = climbing ? std::max(climbTop, p.y) : climbTop;
                                if (climbing && climbTop > foot.y + 150 && p.y < climbTop - 150) {  // fell off: next ladder
                                    std::printf("autopilot: ladder at (%.0f,%.0f) blocked at y %.0f, trying another\n", ld.x, ld.z, climbTop);
                                    badLadders.push_back(ld), climbing = false;
                                }
                                if (tick % 300 == 0 || (climbing && tick % 2 == 0 && std::getenv("HW_TRACE_CLIMB")))
                                    std::printf("autopilot: at (%.0f,%.0f,%.0f) ladder foot (%.0f,%.0f,%.0f) top (%.0f,%.0f,%.0f)%s\n",
                                                p.x, p.y, p.z, foot.x, foot.y, foot.z, top.x, top.y, top.z,
                                                climbing ? " climbing" : "");
                                // up the axis past the high end (as DebugClimbLadder): the walkway is reached by
                                // walking straight on, not by aiming at the profile's highest point (a merlon)
                                const DirectX::XMFLOAT3 aim = climbing ? DirectX::XMFLOAT3{top.x - ax / al * 800, top.y, top.z - az / al * 800} : lineUp;
                                app.camera.yaw = std::atan2(-(aim.x - p.x), aim.z - p.z);
                                in.moveZ = 1;
                            } else {
                                // on the wall: to the beacon (the drop point), then on towards the enemy castle inside
                                // on the wall: straight on towards the enemy castle inside (trap 1004) and drop down
                                overWall = true;
                                DirectX::XMFLOAT3 go = b;
                                for (const auto& bd : app.game->Select().buildings)
                                    if (bd.castle && bd.team == 1) go = {(bd.u - 0.5f) * 65536.0f, p.y, (bd.v - 0.5f) * 65536.0f};
                                app.camera.yaw = std::atan2(-(go.x - p.x), go.z - p.z);
                                in.moveZ = 1;
                            }
                        } else if (!enemy && app.game->MissionBeacon(b)) {
                            const float dx = b.x - p.x, dz = b.z - p.z;
                            steer(p, b);
                            in.moveZ = std::hypot(dx, dz) > 120 ? 1.0f : 0.0f;
                            if (in.moveZ == 0 && app.game->NearestUnbuiltTower(tw)) {  // at the beacon: go to the tower
                                app.camera.yaw = std::atan2(-(tw.x - p.x), tw.z - p.z);
                                in.moveZ = 1;
                            }
                        } else if (DirectX::XMFLOAT3 sp; app.game->PlayerClass() == "cleric" && enemy &&
                                   (app.game->PlayerRiding() ||
                                    ([&] { bool bt; return app.game->NearestOwnSiege(sp, bt) &&
                                           std::hypot(sp.x - p.x, sp.z - p.z) < 1500; })())) {
                            // Siege practice (mission02 ballista step): build the site, mount, aim at the target, fire.
                            bool built = false;
                            app.game->NearestOwnSiege(sp, built);
                            if (app.game->PlayerRiding()) {
                                app.camera.yaw = std::atan2(-(e.x - p.x), e.z - p.z);
                                // tilt the view so the shell's straight line meets the target (from the muzzle,
                                // 150 above the weapon)
                                app.camera.pitch = app.game->CameraBasePitch() - std::atan2(e.y + 60 - (sp.y + 150), std::hypot(e.x - sp.x, e.z - sp.z));
                                in.attack = tick % 10 == 0;
                            } else if (std::hypot(sp.x - p.x, sp.z - p.z) > 150) {
                                steer(p, sp), in.moveZ = 1;
                            } else if (!built) {
                                in.gimmick = true;  // build the materials pile
                            } else if (tick % 30 == 0) {
                                in.use = true;  // mount
                            }
                        } else if (enemy && mage && !khIs("SCR_KEY_HELP_ATTACK")) {  // shoot from range
                            const float dx = e.x - p.x, dz = e.z - p.z, d = std::hypot(dx, dz);
                            if (d > 400) steer(p, e), in.moveZ = 1;  // well inside every shot's reach (Wind Blast pushes back)
                            else app.camera.yaw = std::atan2(-dx, dz), in.guard = true;
                            if (khIs("SCR_KEY_HELP_SHOT_03") && tick % 15 == 0 && shooting) in.skill = 1;  // RT + A: max shot, mid-shot
                        } else if (!enemy && mage && shotHelp) {  // a shot with nothing to aim at
                            in.guard = tick % 30 < 20;
                            if (khIs("SCR_KEY_HELP_SHOT_03") && tick % 15 == 0 && shooting) in.skill = 1;
                        } else if (enemy) {
                            const float dx = e.x - p.x, dz = e.z - p.z, d = std::hypot(dx, dz);
                            if (d > 600) steer(p, e);
                            else app.camera.yaw = std::atan2(-dx, dz);  // forward = (-sin yaw, cos yaw): face the enemy
                            if (d > 180) in.moveZ = 1;
                            else if (tick % 8 == 0) in.attack = true;
                            if (d < 400 && tick % 90 >= 20 && tick % 90 < 60 && tick % 4 == 0) in.skill = 1;  // held a while: lands between Stone casts
                            if (d < 900 && tick % 90 == 75) in.skill = 2;
                            in.guard = d < 300 && (tick / 45) % 4 == 3;
                        } else if (mage || healStep) {  // practice steps keep to their ground: wait there
                        } else if (DirectX::XMFLOAT3 far_e; app.game->NearestEnemy(far_e)) {
                            // a mission target farther away (a review doll across the field): walk to it
                            steer(p, far_e);
                            in.moveZ = 1;
                        } else if (app.game->NearestEnemyGate(gp) && std::hypot(gp.x - p.x, gp.z - p.z) < 700 &&
                                   (breakingGate || std::hypot(p.x - lastPos2.x, p.z - lastPos2.z) < 2)) {
                            // Held at a shut enemy gate on the way to its castle: break the gate (it opens only for its
                            // own team; before 2026-11-15 the autopilot tunnelled through the door panel).
                            breakingGate = true;
                            app.camera.yaw = std::atan2(-(gp.x - p.x), gp.z - p.z);
                            in.moveZ = std::hypot(gp.x - p.x, gp.z - p.z) > 300 ? 1.0f : 0.0f;
                            if (tick % 8 == 0) in.attack = true;
                        } else {  // nothing to do here: push towards the enemy castle, and strike it once there
                            breakingGate = false;
                            in.moveZ = 1;
                            for (const auto& b : app.game->Select().buildings)
                                if (b.castle && b.team == 1) {
                                    const float cx = (b.u - 0.5f) * 65536.0f, cz = (b.v - 0.5f) * 65536.0f;
                                    if (std::hypot(cx - p.x, cz - p.z) < 450) {
                                        app.camera.yaw = std::atan2(-(cx - p.x), cz - p.z);
                                        in.moveZ = std::hypot(cx - p.x, cz - p.z) > 250 ? 1.0f : 0.0f;
                                        if (tick % 8 == 0) in.attack = true;
                                    } else {
                                        steer(p, {cx, p.y, cz});
                                    }
                                }
                        }
                    }
                    if (enchantAim) app.camera.yaw = *enchantAim;
                    if (enchantAim && app.game->PlayerAction().rfind("cast_e_", 0) == 0) in.moveZ = 1;  // pick that ally
                    // An enchant cast waits for a second press (PXCMA01121): launch any cast left open by a stray press
                    // (e.g. A at a shot boundary in the max-shot step), as a player would.
                    if (app.game->PlayerAction().rfind("cast_e_", 0) == 0 && tick % 15 == 7) in.skill = 1;
                    if (app.game->PlayerAtShutOwnGate()) in.gimmick = true;  // the gate opens on E (Revival)
                    lastPos2 = app.game->PlayerPosition();
                    app.game->Update(1.0f / 30, in, app.camera);
                    MatchDocFrame(app, 1.0f / 30);
                    t += 1.0f / 30;
                    if (t >= nextLog) {
                        DirectX::XMFLOAT3 e, p = app.game->PlayerPosition();
                        const float ed = app.game->NearestEnemy(e) ? std::hypot(e.x - p.x, e.z - p.z) : -1;
                        std::printf("autopilot t=%.0f step %s (player %s, AP %.0f, at %.0f,%.0f,%.0f, enemy %.0f away)\n", t,
                                    ex.c_str(), app.game->PlayerAction().c_str(), app.game->PlayerAp(), p.x, p.y, p.z, ed);
                        nextLog += 30;
                    }
                }
                std::printf("autopilot: %s after %.1f s\n", app.game->MissionResult().empty() ? "not finished" : app.game->MissionResult().c_str(), t);
            }
            if (app.args.testLevelUp > 0) {  // level up with the HUD running: the learning roulette plays
                HudFrame(app, 1.0f / 60);  // the spawn's skills recorded first (no roulette for them)
                for (int n = 0; n < app.args.testLevelUp; ++n) {
                    PlayInput up;
                    up.debugLevelUp = true;
                    app.game->Update(1.0f / 60, up, app.camera);
                    for (int i = 0; i < 90; ++i) {
                        app.game->Update(1.0f / 60, {}, app.camera);
                        HudFrame(app, 1.0f / 60);
                        if (n == app.args.testLevelUp - 1 && i == 20 && !app.args.screenshot.empty()) {  // mid-roll capture
                            app.renderer.Render(app.camera, app.options);
                            DrawUi(app, 0.75f);
                            app.renderer.SaveBmp(app.args.screenshot.parent_path() / "roulette_mid.bmp");
                        }
                    }
                }
            }
            if (!app.args.testSelect.empty()) {  // die, drive the original select screen, respawn
                PlayInput die;
                die.debugDie = true;
                app.game->Update(1.0f / 30, die, app.camera);
                float t = 0;
                auto step = [&](int frames) {
                    for (int i = 0; i < frames; ++i) {
                        app.game->Update(1.0f / 30, {}, app.camera);
                        HudFrame(app, 1.0f / 30);
                        MatchSelectFrame(app, 1.0f / 30);
                        t += 1.0f / 30;
                    }
                };
                step(int(30 * 2.5f));  // the die action, then the screen opens
                // Steps: key names, "wait:N" (frames), "shot:NAME" (render now to NAME.bmp beside --screenshot).
                const std::string& spec = app.args.testSelect;
                for (size_t pos = 0; pos < spec.size();) {
                    const size_t comma = std::min(spec.find(',', pos), spec.size());
                    const std::string tok = spec.substr(pos, comma - pos);
                    pos = comma + 1;
                    if (tok.rfind("wait:", 0) == 0) {
                        step(std::atoi(tok.c_str() + 5));
                    } else if (tok.rfind("shot:", 0) == 0) {
                        const fs::path out = app.args.screenshot.parent_path() / (tok.substr(5) + ".bmp");
                        app.renderer.Render(app.camera, app.options);
                        DrawUi(app, 0.75f);
                        app.renderer.SaveBmp(out);
                        std::printf("test-select: shot %s\n", out.string().c_str());
                    } else if (const int code = KeyCodeByName(tok)) {
                        if (app.matchSelect) app.matchSelect->vm->KeyEvent(code, true, 0);
                        step(1);
                        if (app.matchSelect) app.matchSelect->vm->KeyEvent(code, false, 0);
                        step(1);
                    }
                }
                if (app.matchSelect) std::printf("test-select: screen still open\n");
                const std::string shotAfter = app.args.screenshot.string();
                while (!app.game->Alive() && t < 60) step(1);
                const auto& p = app.game->Position();
                std::printf("test-select: %s after %.1fs at (%.0f, %.0f, %.0f)\n", app.game->Alive() ? "respawned" : "still dead",
                            t, p.x, p.y, p.z);
                step(20);
                (void)shotAfter;
            }
            if (app.args.routeReport) app.game->DebugRouteReport();
            if (app.args.testForceRespawn.size() == 4) {
                const auto& v = app.args.testForceRespawn;
                app.game->DebugForceRespawn({v[0], v[1], v[2]}, v[3]);
            }
            for (int round = 0; app.args.testRespawnChoice >= 0 && round < app.args.testRespawnCount; ++round) {
                // die, choose, and wait out the respawn timer
                PlayInput die;
                die.debugDie = true;
                app.game->Update(1.0f / 30, die, app.camera);
                PlayInput pick;
                pick.selectRespawn = app.args.testRespawnChoice;
                app.game->Update(1.0f / 30, pick, app.camera);
                float waited = 2.0f / 30;
                while (!app.game->Alive() && waited < 60) {
                    app.game->Update(1.0f / 30, {}, app.camera);
                    waited += 1.0f / 30;
                }
                const auto& p = app.game->Position();
                std::printf("respawned after %.1fs at (%.0f, %.0f, %.0f)\n", waited, p.x, p.y, p.z);
                for (int i = 0; i < 20; ++i) app.game->Update(1.0f / 30, {}, app.camera);  // finish appearing
            }
        }

        if (app.game && app.args.finalYaw < 1e8f) {
            app.camera.yaw = app.args.finalYaw * 3.14159265f / 180.0f;
            app.game->Update(0, {}, app.camera);
        }
        if (!app.args.screenshot.empty()) {  // headless capture for tests
            Animate(app, 0);
            // The HUD movie shows the final match state (30 frames: its intro tweens settle); --hud-frames N runs more
            // (e.g. a whole 165-frame banner).
            for (int i = 0; i < app.args.hudFrames; ++i) HudFrame(app, 1.0f / 60);
            if (app.hudMovie) std::printf("hud: %s\n", app.hudMovie->hud->log.c_str());
            app.renderer.Render(app.camera, app.options);
            DrawUi(app, 0.75f);
            if (app.movie) std::printf("ui backdrop blends drawn: %zu\n", app.renderer.ui().blendsDrawn_);
            if (app.movie) std::printf("ui filters drawn: %zu\n", app.renderer.ui().filtersDrawn_);
            if (app.movie)
                std::printf("ui nine-slice shapes drawn: %zu vector, %zu bitmap; colour-transformed bitmaps: %zu\n",
                            app.renderer.ui().scale9OutlineShapes_, app.renderer.ui().scale9BitmapShapes_,
                            app.renderer.ui().tintedBitmaps_);
            app.renderer.SaveBmp(app.args.screenshot);
            std::printf("saved %s\n", app.args.screenshot.string().c_str());
            DestroyWindow(app.hwnd);
            return 0;
        }
        ShowWindow(app.hwnd, SW_SHOW);
        MSG msg = {};
        const ULONGLONG start = GetTickCount64();
        ULONGLONG lastTick = start;
        while (msg.message != WM_QUIT) {
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }
            ULONGLONG now = GetTickCount64();
            if (app.match && WaitForSingleObject(app.match, 0) == WAIT_OBJECT_0) {  // a flow child closed
                DWORD code = 0;
                GetExitCodeProcess(app.match, &code);
                CloseHandle(app.match);
                app.match = nullptr;
                std::printf("ui %s ended (exit %lu)\n", app.matchStage == 2 ? "result screen" : "match", code);
                // match -> the original result screen (UI_menu2/result.sgfx) -> back to the flow's stage list
                std::wstring saveArgs;  // the result screen claims rewards into the same save (and policy)
                if (!app.args.saveFile.empty()) saveArgs += L" --save-file \"" + Wide(app.args.saveFile) + L"\"";
                if (!app.args.rewardPolicy.empty()) saveArgs += L" --reward-policy \"" + app.args.rewardPolicy.wstring() + L"\"";
                if (app.matchStage == 1 && fs::exists(app.matchResult) &&
                    StartChild(app, L"--ui result --data \"" + app.args.dataDir.wstring() + L"\" --result-file \"" +
                                        app.matchResult.wstring() + L"\"" + saveArgs + L" " + Wide(app.args.flowResultArgs))) {
                    app.matchStage = 2;
                } else {
                    app.matchStage = 0;
                    std::printf("ui back to %s\n", app.flow ? app.flow->Current().c_str() : "(movie)");
                    if (app.flow) app.flow->ReturnFromMatch();  // cursor back to the first stage, as the original
                    if (const int scene = StageBackdropScene(app.matchStageFile); scene >= 0 && app.bgPlayer)
                        LoadMenuBackdrop(app, scene);  // the played stage's scenery behind the menus
                    ShowWindow(app.hwnd, SW_SHOW);
                    SetForegroundWindow(app.hwnd);
                    app.returned = true;
                }
            }
            // Play mode launched by the flow: write the result when the match ends, close a few seconds later.
            if (app.game && !app.args.resultFile.empty() && app.game->MatchOver()) {
                if (app.matchOverTime < 0) WriteResult(app), app.matchOverTime = 0;
                app.matchOverTime += float(now - lastTick) / 1000.0f;
                if (app.matchOverTime > 4) PostMessageW(app.hwnd, WM_CLOSE, 0, 0), app.matchOverTime = -1e9f;
            }
            if (app.args.ui == "movie" && app.movieVm && !app.match) {  // live movie: frames at its rate, pad input
                const float dt = float(now - lastTick) / 1000.0f;
                for (const KeyTransition& k : app.moviePad.Poll(dt)) MovieKey(app, k.code, k.down);
                const bool pad = app.moviePad.connected || app.args.padGlyphs;  // pad glyphs with a pad, key caps without
                if (pad != app.movieState.glyphAlias.empty())
                    app.movieState.glyphAlias = pad ? std::map<std::string, std::string>{} : KeyboardGlyphs();
                app.movieClock += dt;
                const float frame = 1.0f / std::max(1.0f, app.movie->frameRate);
                for (int n = 0; app.movieClock >= frame && n < 4; ++n) {
                    app.movieClock -= frame;
                    MovieFrame(app);
                    LiveInput(app);
                    if (app.returned) ++app.returnedFrames;
                }
                app.movieClock = std::min(app.movieClock, frame);
            }
            if (app.game) {
                app.game->Update(float(now - lastTick) / 1000.0f, app.matchSelect ? PlayInput{} : PollInput(app), app.camera);
                HudFrame(app, float(now - lastTick) / 1000.0f);
                MatchSelectFrame(app, float(now - lastTick) / 1000.0f);
                MatchDocFrame(app, float(now - lastTick) / 1000.0f);
            }
            else Animate(app, float(now - lastTick) / 1000.0f);
            lastTick = now;
            app.renderer.Render(app.camera, app.options);
            DrawUi(app, float(now - start) / 1000.0f);
            if (app.returned && app.returnedFrames >= 90 && !app.args.flowReturnShot.empty()) {  // end-to-end check
                app.renderer.SaveBmp(app.args.flowReturnShot);
                std::printf("ui returned screenshot %s\n", app.args.flowReturnShot.string().c_str());
                app.args.flowReturnShot.clear();
                DestroyWindow(app.hwnd);
                continue;
            }
            app.renderer.Present();
        }
        g_app = nullptr;
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
