// Menu flow over the original UI_main/multiplay_true.sgfx movie, driven from the game's own menu table
// (Data/json/menu/menuButtonParam.json) through the movie's API (setupTitle, setupMenu, setBtnInfo, selectBtn,
// pushBtn, setupStageSelect, setStageName/Info, selectStage, refreshScreen ...).
//
// Routing and movie-call contract (shared by every screen):
//   - Scene routing: MenuFlow owns the vsc_* scene stack. Menu-table scenes open here; any other scene is offered to
//     `openScreen` (a host screen on another movie). A host screen finishes with Return(), which reopens the scene
//     it came from with its selection.
//   - Movie calls: one UiMovie (As2UiMovie) per movie. Calls the native wraps go through MenuController (ui_controller.h:
//     exact argument types, validation, call order and side calls recovered from the executable); calls with no
//     recovered wrapper go through MovieCall on the same movie. Both log "ui call method(args)".
//   - SceneModeState is polled every frame through MenuController::PollSceneModeState.
// Input routing and scene sequencing of the native sit in protected code (docs/UI_CONTROLLER_RECOVERY.md). Exact from
// data: menus, labels, help texts, key help, actions (inA_/inB_), sounds (seA_/seB_ via SE_ACT_* ids), state bits.
// INFERRED (see docs/UI_REBUILD.md): the vsc_* scene -> menu name mapping, the descriptor built from the menu table,
// SE_ACT -> SE_SYS cue mapping, cursor wrap, per-frame refreshScreen(), the PC main menu (mainWif with button 1
// relabelled $TXMMA00031), the PC per-button key help.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "ui_controller.h"

namespace hw {

class As2Vm;
class SgfxPlayer;
class StringTable;
struct As2Value;

// Keyboard bindings: the 45 compiled fields (docs/KEYBOARD_NATIVE_CONTRACT.md) overlaid by
// Data/json/game/KeyboardCustomize.json "Default", and the PC string tokens built on them:
// "[mapMenu]" -> binding 77 -> KEYNAME_021 "[ M ]".
class KeyBindings {
public:
    void Load(const std::filesystem::path& dataDir);
    int Code(const std::string& field) const;  // effective code of a field (any spelling Norm folds), -1 if unknown
    // Layer 3, the account / launcher overlay (the original's ConfigurationByLauncher): field -> code. The save
    // profile keeps it as settings "bind.<field>" (editable, persisted). The user's choice (2026-11-03) is the
    // Happy Clone account's bindings as its default: shot MOUSE2, camReset Q, mapMenu TAB, camUp X, camDown C
    // (observed on the clone's Controls page). Fields absent here keep the table / compiled values.
    void ApplyAccount(const std::map<std::string, int>& overrides);
    static std::map<std::string, int> CloneAccountDefaults();
    static const std::vector<std::pair<std::string, int>>& CompiledFields();  // the 44 key fields, native order
    static int CodeByName(const std::string& name);  // "Q", "TAB", "MOUSE2", "F1", "SPACE" or a number; -1 if unknown
    std::map<std::string, int> TableLayer() const { return table_; }  // compiled + table (reset target)
    static std::wstring KeyName(int code, const StringTable& strings);  // KEYNAME_nnn text, "" if none
    // Replaces every [token] the bindings resolve; unknown tokens stay as written.
    std::wstring Expand(const std::wstring& text, const StringTable& strings) const;
    static int KeyNameIndex(int code);  // KEYNAME_nnn index for a binding code, -1 if none
    bool Empty() const { return codes_.empty(); }
    // The Controls page's key column ($CUSTOMIZE_nn): the native resolves row nn by binding-field index, not by the
    // [token] written in the string (CUSTOMIZE_34 reads [MoveBack] but shows the move-left key, as Happy Clone does).
    // Returns false for keys it does not handle (the caller translates them as usual).
    bool CustomizeText(const std::string& key, const StringTable& strings, std::wstring& out) const;

private:
    std::map<std::string, int> codes_;  // lower-case action -> key code (effective)
    std::map<std::string, int> table_;  // compiled + table layers, before the account overlay
};

struct MenuDef {
    std::string name, title;
    std::vector<std::string> keyHelp, labels, help, inA, seA, inB, seB;
    std::vector<int> state;
    int menuType = 0;
    float waitTime = 0;
    bool hasNews = false, hasNotice = false, hasHelp = false, hasKeyHelp = false, hasInfo = false;
    int listType = -1;  // useListType_ when present
};

struct StageEntry {
    std::string file;  // mini stage stem, e.g. "sligB"
    std::string nameKey;
    int playTime = 0, quickPlayTime = 0, playerNum = 0, size = 0, picNo = 0, menuNum = 0;
};

class MenuFlow {
public:
    MenuFlow(As2Vm& vm, SgfxPlayer& player, const std::filesystem::path& dataDir);
    void Start(const std::string& scene = "vsc_title");
    void Frame(float dt);                 // after each movie frame
    void Key(int code, bool down);        // host key transitions (Flash codes, ui_input.h)
    const std::string& Current() const { return current_; }
    int Selected() const { return sel_; }
    int Page() const { return page_; }
    void SetPage(int page);               // stage list page (0-based; wraps)
    void GridMove(int code);              // stage list arrows: two-column grid, page turns at column ends
    // Back on the stage list after a match and its result: the original resets the cursor to the first stage of
    // page 1 (Happy Clone v3_return.png, 2026-11-02).
    void ReturnFromMatch();
    static constexpr int kPageSize = 11;  // stage_select.right.buttons.button1..11

    std::function<void(const std::string&)> log;
    const StringTable* strings = nullptr;                                 // key help per button (SetKeyHelp)
    std::function<void(int seSys)> playSe;                                // SE_SYS id
    std::function<void(const StageEntry& stage, int difficulty)> launch;  // skirmish start
    // Scene routing for screens outside the menu table (Dress-Up, Options, ...): called with the vsc_* scene; return
    // true when a host screen takes over. The flow keeps its stack and resumes with Return().
    std::function<bool(const std::string& scene)> openScreen;
    // The native Yes/No dialog over the menus (message "$KEY"); calls back with the choice. False if unavailable.
    std::function<bool(const std::string& message, std::function<void(bool yes)> done)> confirm;
    bool tutorialDone = false;            // save profile: Skirmish asks to play the tutorial first until set
    void Return();                        // a host screen finished: reopen the scene it was opened from
    const std::string& HostScene() const { return hostScene_; }  // scene of the running host screen ("" if none)

    std::map<std::string, MenuDef> menus;
    std::vector<StageEntry> stages;

    // Local menu content (--menu-content FILE.json): offline test data for the service-populated news ticker and
    // signboard ("kanban") panel, fed through the movie's own setters. Not live content; with no file both stay
    // hidden, as the movie does when the service supplies nothing (docs/UI_REBUILD.md "Local menu content").
    bool LoadContent(const std::filesystem::path& file);
    struct Content {
        std::string snapshot;                 // label / date of the fixture
        std::string newsText;                 // setNewsString(str, seconds) on menus with hasNews_
        double newsSeconds = 20;
        std::string kanbanText;               // setNoticeString(text, type) on menus with hasNotice_
        int kanbanType = 0;                   // 0 main text field, 1 alternate kanban2 panel
    } content;

private:
    void Open(const std::string& scene, bool push);
    void OpenMenu(const MenuDef& m);
    void OpenStageSelect(const MenuDef& m);
    void Back();
    void Act(const std::string& action, const std::string& se);
    void Move(int dir);
    void Select(int i);
    void FillStagePage();
    void SetKeyHelp(const std::string& key);
    int Pages() const;
    int PageCount() const;               // stages on the current page
    const StageEntry* Stage(int i) const;  // i-th button of the current page
    void MovieCall(const std::string& fn, const std::vector<UiValue>& args);  // no recovered native wrapper
    MenuDescriptor Descriptor(const MenuDef& m, bool news) const;
    void Log(const std::string& s) { if (log) log(s); }

    As2Vm& vm_;
    SgfxPlayer& player_;
    As2UiMovie movie_;
    MenuController ctl_;
    std::string hostScene_;
    MenuController::ScenePath lastScenePath_ = MenuController::ScenePath::ReadFailed;
    std::string current_;  // menu name
    std::vector<std::pair<std::string, int>> stack_;  // (menu, selection) to return to
    int sel_ = 0;
    int difficulty_ = 1;
    int page_ = 0;
    float pendingTime_ = -1;
    std::string pending_;
};

// Result screen on the original UI_menu2/result.sgfx after a local match, from Game::ResultJson: the movie's score
// page (screenMode 0, menuMode 0) filled through its own API (setTeamTag, setPlayerNum, setPlayer, setPageAndPlayerNum,
// setTitle, openScreen). INFERRED: own team in rows 1.., the other team from row 16 (the movie keeps 31 rows); team
// tags are online clan names (empty offline); score is not computed by the runtime yet (0). Enter / Esc closes it.
class ResultScreen {
public:
    ResultScreen(As2Vm& vm, SgfxPlayer& player) : vm_(vm), player_(player) {}
    bool Load(const std::filesystem::path& file);
    void Start();
    void Frame(float dt);
    void Key(int code, bool down);
    std::function<void(const std::string&)> log;
    std::function<void(int seSys)> playSe;
    std::function<void()> done;
    std::string winner, team;
    int screenMode = 0;  // openScreen labels: a0 Total (the original opens here), a1 Class, a2 Scoreboard
    int ScreenMode() const;

private:
    struct Row {
        std::string name, team;
        int level = 1, kills = 0, deaths = 0, towers = 0;
        float exp = 0, nextExp = 0;
        std::string cls;
        bool player = false;
    };
    std::vector<Row> rows_;
    As2Vm& vm_;
    SgfxPlayer& player_;
    bool closing_ = false;
    void Call(const std::string& fn, const std::vector<As2Value>& args);
};

}  // namespace hw
