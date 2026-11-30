#include "ui_flow.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

#include "as2.h"
#include "json.h"
#include "sgfx_player.h"
#include "strings.h"

namespace hw {

namespace fs = std::filesystem;

// ------------------------------------------------------------------------------------------------ key tokens

namespace {
std::string Norm(std::string s) {  // "skillA_1" / "skillA1" / "voiceMacro_up" / "voiceMacroUp" -> one form
    std::string o;
    for (char c : s)
        if (c != '_' && c != ' ') o += char(std::tolower(static_cast<unsigned char>(c)));
    return o;
}
}  // namespace

void KeyBindings::Load(const fs::path& dataDir) {
    codes_.clear();
    // Layer 1: the 45 compiled keyboard fields (constructor 85C320, recovered by Codex: docs/KEYBOARD_NATIVE_CONTRACT.md,
    // work/codex/keyboard_recovery/output/contract.json). Mouse codes: 256/512/1024/1280/1536 = buttons 1..5,
    // 1792/1793 = wheel up/down. skillChange_WheelDelay (float) is kept apart from the key codes.
    for (const auto& [name, code] : CompiledFields()) codes_[Norm(name)] = code;
    // Layer 2: the shipped table keyboard_["Default"] overrides what it lists (skillA/B/teamSkill 1/2/3,
    // control_mode 1 = Beginner, ...). Layer 3, the launcher/account overlay (HappyWarsLauncher.json
    // ConfigurationByLauncher) the original applies when present, is not modelled yet.
    const Json j = LoadJson(dataDir / "json" / "game" / "KeyboardCustomize.json");
    for (const auto& [k, v] : j["JsonGameEnvironment"]["keyboard_"]["Default"].Members())
        if (v.type() == Json::Type::Number && Norm(k) != "skillchangewheeldelay") codes_[Norm(k)] = int(v.Number());
    // Text aliases used by the strings: [JoinTeamSkill] is teamskill_Join (no separate field); the CUSTOMIZE strings
    // write the movement fields as [MoveFront] etc., which Norm already folds into move_front etc.
    codes_["jointeamskill"] = codes_["teamskilljoin"];
    table_ = codes_;
}

// Layer 1: the 44 compiled key defaults (HappyWars.exe, docs/KEYBOARD_NATIVE_CONTRACT.md), in the native field order.
const std::vector<std::pair<std::string, int>>& KeyBindings::CompiledFields() {
    static const std::vector<std::pair<std::string, int>> kCompiled = {
        {"move", 0},          {"attack", 256},          {"skillA", 67},          {"skillB", 88},
        {"teamSkill", 90},    {"skillChange", 16},      {"skillA_1", 97},        {"skillA_2", 98},
        {"skillA_3", 99},     {"skillB_1", 100},        {"skillB_2", 101},       {"skillB_3", 102},
        {"skillY_1", 103},    {"skillY_2", 104},        {"skillY_3", 105},       {"shot", 32},
        {"gimmick", 69},      {"specialAttack", 70},    {"camRotL", 512},        {"camRotR", 512},
        {"camUp", 1792},      {"camDown", 1793},        {"camReset", 1024},      {"gameMenu", 27},
        {"mapMenu", 77},      {"voiceMacro", 86},       {"voiceMacro_up", 112},  {"voiceMacro_left", 113},
        {"voiceMacro_right", 114}, {"voiceMacro_down", 115}, {"gimShot", 256},   {"gimReload", 82},
        {"gimChange", 512},   {"gimGetOff", 69},        {"move_front", 'W'},     {"move_left", 'A'},
        {"move_back", 'S'},   {"move_right", 'D'},      {"skillChange_mouse", 32}, {"control_mode", 0},
        {"skillChange_WheelRevers", 0}, {"wheelKeyCam", 16}, {"skillUse_Key", 32}, {"teamskill_Join", 'T'}};
    return kCompiled;
}

// A key name as the Controls page writes it (KEYNAME_* English: "Q", "TAB", "MOUSE2", "F1", "SPACE" ...) or a number.
int KeyBindings::CodeByName(const std::string& name) {
    std::string n;
    for (char c : name) n += char(std::toupper(static_cast<unsigned char>(c)));
    if (n.empty()) return -1;
    if (n.size() > 1 && std::all_of(n.begin(), n.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }))
        return std::stoi(n);
    if (n.size() == 1 && ((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= '0' && n[0] <= '9'))) return n[0];
    if (n.size() >= 2 && n.size() <= 3 && n[0] == 'F' && std::isdigit(static_cast<unsigned char>(n[1]))) {
        const int f = std::stoi(n.substr(1));
        if (f >= 1 && f <= 12) return 111 + f;
    }
    static const std::pair<const char*, int> kNames[] = {
        {"MOUSE1", 256}, {"MOUSE2", 512}, {"MOUSE3", 1024}, {"MOUSE4", 1280}, {"MOUSE5", 1536},
        {"WHEELUP", 1792}, {"WHEELDOWN", 1793}, {"TAB", 9}, {"SHIFT", 16}, {"CTRL", 17}, {"ALT", 18},
        {"ENTER", 13}, {"BACKSPACE", 8}, {"ESC", 27}, {"UP", 38}, {"DOWN", 40}, {"LEFT", 37}, {"RIGHT", 39},
        {"INSERT", 45}, {"HOME", 36}, {"DELETE", 46}, {"END", 35}, {"PAGEUP", 33}, {"PAGEDOWN", 34}, {"SPACE", 32}};
    for (const auto& [k, v] : kNames)
        if (n == k) return v;
    return -1;
}

std::map<std::string, int> KeyBindings::CloneAccountDefaults() {
    return {{"shot", 512}, {"camReset", 'Q'}, {"mapMenu", 9}, {"camUp", 'X'}, {"camDown", 'C'}};
}

void KeyBindings::ApplyAccount(const std::map<std::string, int>& overrides) {
    codes_ = table_;
    for (const auto& [field, code] : overrides)
        if (codes_.count(Norm(field))) codes_[Norm(field)] = code;
    codes_["jointeamskill"] = codes_["teamskilljoin"];
}

int KeyBindings::Code(const std::string& field) const {
    auto it = codes_.find(Norm(field));
    return it != codes_.end() ? it->second : -1;
}

std::wstring KeyBindings::KeyName(int code, const StringTable& strings) {
    const int idx = KeyNameIndex(code);
    if (idx < 0) return L"";
    char key[16];
    std::snprintf(key, sizeof(key), "KEYNAME_%03d", idx);
    const std::wstring* name = strings.Find(key);
    return name ? *name : L"";
}

bool KeyBindings::CustomizeText(const std::string& key, const StringTable& strings, std::wstring& out) const {
    if (key.rfind("CUSTOMIZE_", 0) != 0) return false;
    // Row index -> binding field. Rows 33..36 are the native fields' display indices (front 33, left 34, back 35,
    // right 36: KEYBOARD_NATIVE_CONTRACT.md) and disagree with the [MoveBack] / [MoveLeft] written in 34 / 35. Other
    // rows keep their token (the localized row number need not equal the native index: join team is native 44).
    static const std::map<int, const char*> kByIndex = {{33, "movefront"}, {34, "moveleft"}, {35, "moveback"},
                                                        {36, "moveright"}};
    const int index = std::atoi(key.c_str() + 10);
    auto it = kByIndex.find(index);
    if (it == kByIndex.end()) return false;
    auto code = codes_.find(it->second);
    if (code == codes_.end()) return false;
    char name[16];
    std::snprintf(name, sizeof(name), "KEYNAME_%03d", KeyNameIndex(code->second));
    const std::wstring* text = KeyNameIndex(code->second) >= 0 ? strings.Find(name) : nullptr;
    if (!text) return false;
    out = *text;
    return true;
}

// KEYNAME_000..106 order (plxDict): mouse 1-5, wheel up/down, tilt L/R, A-Z, 0-9, F1-F12, ', TAB, SHIFT, RSHIFT,
// CTRL, RCTRL, ALT, RALT, ENTER, BS, ESC, - = ^ \ [ ] : ; , . /, arrows up/down/left/right, INS HOME DEL END PGUP
// PGDN, keypad / * - + ENT 0-9, SPACE, KP_DEC, @. Binding codes are VK codes plus the game's extended mouse codes
// (original table 13F53F0): 256/512/1024/1280/1536 = mouse 1..5, 1792/1793 = wheel up/down, 1794/1795 = tilt.
int KeyBindings::KeyNameIndex(int c) {
    switch (c) {
        case 256: return 0;  case 512: return 1;  case 1024: return 2; case 1280: return 3; case 1536: return 4;
        case 1792: return 5; case 1793: return 6; case 1794: return 7; case 1795: return 8;
        default: break;
    }
    if (c >= 'A' && c <= 'Z') return 9 + (c - 'A');
    if (c >= '0' && c <= '9') return 35 + (c - '0');
    if (c >= 112 && c <= 123) return 45 + (c - 112);  // F1-F12
    if (c >= 96 && c <= 105) return 94 + (c - 96);    // keypad 0-9
    switch (c) {
        case 9: return 58;  case 16: return 59; case 17: return 61; case 18: return 63; case 13: return 65;
        case 8: return 66;  case 27: return 67; case 38: return 79; case 40: return 80; case 37: return 81;
        case 39: return 82; case 45: return 83; case 36: return 84; case 46: return 85; case 35: return 86;
        case 33: return 87; case 34: return 88; case 111: return 89; case 106: return 90; case 109: return 91;
        case 107: return 92; case 32: return 104; case 110: return 105;
        default: return -1;
    }
}

std::wstring KeyBindings::Expand(const std::wstring& text, const StringTable& strings) const {
    std::wstring out;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == L'[') {
            const size_t close = text.find(L']', i);
            if (close != std::wstring::npos && close - i < 40) {
                std::string token;
                for (size_t k = i + 1; k < close; ++k) token += char(text[k]);
                const std::string n = Norm(token);
                int code = -1;
                if (n == "move" && Code("move") == 0) {
                    // move = 0 selects the four directional fields (native 813576). The original's single-key name
                    // lookup has no composite form (E0B160 returns empty for 0): "[ W ] [ A ] [ S ] [ D ]" is OUR
                    // presentation of those four recovered fields, not a recovered string.
                    std::wstring all;
                    for (const char* f : {"move_front", "move_left", "move_back", "move_right"}) {
                        const std::wstring name = KeyName(Code(f), strings);
                        if (name.empty()) {
                            all.clear();
                            break;
                        }
                        all += (all.empty() ? L"" : L" ") + name;
                    }
                    if (!all.empty()) {
                        out += all;
                        i = close + 1;
                        continue;
                    }
                }
                if (auto it = codes_.find(n); it != codes_.end()) code = it->second;
                else if (n.rfind("mouse", 0) == 0 && n.size() == 6 && n[5] >= '1' && n[5] <= '5') code = -2 - (n[5] - '1');
                else if (n == "space") code = 32;
                int idx = code <= -2 ? -(code + 2) : KeyNameIndex(code);  // MOUSE1..5 -> KEYNAME_000..004
                char key[16];
                std::snprintf(key, sizeof(key), "KEYNAME_%03d", idx);
                if (idx >= 0)
                    if (const std::wstring* name = strings.Find(key)) {
                        out += *name;
                        i = close + 1;
                        continue;
                    }
            }
        }
        out += text[i++];
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ flow

namespace {

std::vector<std::string> Strings(const Json& a) {
    std::vector<std::string> v;
    for (const auto& x : a.Items()) v.push_back(x.String());
    return v;
}

std::string At(const std::vector<std::string>& v, int i) { return i >= 0 && i < int(v.size()) ? v[size_t(i)] : std::string(); }

// SE_ACT_* (native enum, registration at 0xA454F7..: NONE 0, OK 1, CANCEL 2, OK_OR_CANCEL 3, TITLE_OK 4) -> SE_SYS id.
// INFERRED: the SE_ACT -> SE_SYS step is not traced; OK/CANCEL share their names and numbers with SE_SYS_OK/CANCEL.
int SeActToSys(const std::string& se) {
    if (se == "SE_ACT_OK" || se == "SE_ACT_OK_OR_CANCEL") return 1;   // SE_SYS_OK -> SE000050
    if (se == "SE_ACT_CANCEL") return 2;                               // SE_SYS_CANCEL -> SE000100
    if (se == "SE_ACT_TITLE_OK") return 22;                            // SE_SYS_TITLE_START -> SE000050
    return -1;
}

// vsc_* scene ids used by inA_/inB_ -> menu table entries (INFERRED from the names; the PC main menu is mainWif).
const std::map<std::string, std::string> kScenes = {
    {"vsc_title", "title"},           {"vsc_mainmenu", "mainWif"},   {"vsc_gameplay", "gamePlay"},
    {"vsc_singlemode", "singlemode"}, {"vsc_comlevel", "comlevel"},  {"vsc_rankingmenu", "rankingmenu2"},
    {"vsc_mul", "multiplay"},         {"vsc_coopmenu", "coopmenu"},  // vsc_tut: a host screen (UI_menu campaign)
    {"vsc_quickmatch", "sc_quickmatch"}, {"vsc_privatematch", "sc_privatematch"},
    {"vsc_stageselect", "sc_stageselect"},
};

constexpr int kHidden = 128 | 256;  // setupBtn hides a button for either bit
constexpr int kDisabled = 8;        // setupBtn: disabled

// Button icon (menu.button.buttonN.icon frame; 0 = none) by label. The icon sprite's 8 frames are Multiplayer,
// Single Player, Happy Cards, Item Shop, Dress-Up, Stats, Happy Spinner, Mission. INFERRED: the native picks them
// per menu entry (protected); this label map reproduces the clone's Play menu exactly.
int ButtonIcon(const std::string& label) {
    static const std::map<std::string, int> icons = {
        {"$TXMMA00001", 1}, {"$TXMMA00002", 2}, {"$TXMHS00003", 3}, {"$TXMMA00106", 4},
        {"$TXMMA00004", 5}, {"$TXMMA00101", 6}, {"$TXMHS00002", 7}, {"$TXMIS00001", 8}};
    auto it = icons.find(label);
    return it != icons.end() ? it->second : 0;
}

// The state bits as the PC build applies them: the clone shows Item Shop although the table gives it 256 (one of
// setupBtn's two hide bits), so 256 is cleared (INFERRED; 128 still hides, e.g. Recommendations).
int ButtonState(const MenuDef& m, int i) {
    const int st = i < int(m.state.size()) ? m.state[size_t(i)] : 0;
    return st & ~256;
}

}  // namespace

// MenuController button count (this+0x48) is not recovered for these screens; 32 covers every table menu and the
// 11 stage buttons (ASSUMED).
MenuFlow::MenuFlow(As2Vm& vm, SgfxPlayer& player, const fs::path& dataDir)
    : vm_(vm), player_(player), movie_(vm, player), ctl_(&movie_, 32) {
    movie_.log = [this](const std::string& s) { Log(s); };
    const Json menuJson = LoadJson(dataDir / "json" / "menu" / "menuButtonParam.json");
    for (const auto& [name, m] : menuJson["JsonMenuParam"]["menu_"].Members()) {
        MenuDef d;
        d.name = name;
        d.title = m["titleName_"].String();
        d.keyHelp = Strings(m["keyHelp_"]);
        d.labels = Strings(m["btnLabel_"]);
        d.help = Strings(m["btnHelp_"]);
        d.inA = Strings(m["inA_"]);
        d.seA = Strings(m["seA_"]);
        d.inB = Strings(m["inB_"]);
        d.seB = Strings(m["seB_"]);
        for (const auto& s : m["state_"].Items()) d.state.push_back(int(s.Number()));
        d.menuType = int(m["menuType_"].Number());
        d.waitTime = float(m["waitTime_"].Number());
        d.hasNews = m["hasNews_"].Bool(), d.hasNotice = m["hasNotice_"].Bool(), d.hasHelp = m["hasHelp_"].Bool();
        d.hasKeyHelp = m["hasKeyHelp_"].Bool(), d.hasInfo = m["hasInfo_"].Bool();
        if (m["useListType_"].type() == Json::Type::Number) d.listType = int(m["useListType_"].Number());
        menus[name] = d;
    }
    // PC main menu: button 1 of mainWif has no action in the table; the clone shows "Update Information" there and
    // the executable references $TXMMA00031 (RVA 0x13ED824) from protected code. INFERRED relabel.
    if (auto it = menus.find("mainWif"); it != menus.end() && it->second.labels.size() > 1) it->second.labels[1] = "$TXMMA00031";
    // Skirmish stages as the PC build lists them (Rally Point captures, three pages): every gemini_stage_table entry
    // with a nonzero MenuNum and a mini stage file, ordered by MenuNum, 11 per page (the movie's hsBeginPage pager).
    // The debug test maps are included (they carry MenuNum 26/27 and show on page 3); sbabB (MenuNum 0) is not.
    const Json table = LoadJson(dataDir / "json" / "stage" / "gemini_stage_table.json");
    int row = 0;
    for (const auto& [key, st] : table["JsonStageInfomationTable"]["stage_"].Members()) {
        ++row;
        const int menuNum = int(st["MenuNum"].Number());
        if (menuNum <= 0) continue;
        if (!fs::exists(dataDir / "stage" / "mini" / (key + ".bres"))) continue;
        StageEntry e;
        e.file = key;
        e.nameKey = st["NameTextID"].String();
        e.playTime = int(st["PlayTime"].Number());
        e.quickPlayTime = int(st["QuickPlayTime"].Number());
        e.playerNum = int(st["PlayerNum"].Number());
        const std::string size = st["StageSize"].String();
        e.size = size == "LARGE" ? 2 : size == "MIDDLE" ? 1 : 0;  // movie: 0 Small, 1 Medium, 2 Large
        // stage_select.mapflame frames follow the table rows (frame 1 = scloA, 7 = sligA), as the clone's previews
        // show; INFERRED for the rows past 11 (the revival's added frames).
        e.picNo = row;
        e.menuNum = menuNum;
        stages.push_back(e);
    }
    std::stable_sort(stages.begin(), stages.end(), [](const StageEntry& a, const StageEntry& b) { return a.menuNum < b.menuNum; });
}

int MenuFlow::Pages() const { return std::max(1, (int(stages.size()) + kPageSize - 1) / kPageSize); }

int MenuFlow::PageCount() const {
    return std::max(0, std::min(kPageSize, int(stages.size()) - page_ * kPageSize));
}

const StageEntry* MenuFlow::Stage(int i) const {
    const int k = page_ * kPageSize + i;
    return i >= 0 && i < kPageSize && k < int(stages.size()) ? &stages[size_t(k)] : nullptr;
}

bool MenuFlow::LoadContent(const fs::path& file) {
    std::FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) return false;
    std::string text;
    char buf[4096];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    std::fclose(f);
    const Json j = Json::Parse(text);
    content.snapshot = j["snapshot"].String();
    content.newsText = j["news"]["text"].String();
    if (j["news"]["seconds"].type() == Json::Type::Number) content.newsSeconds = j["news"]["seconds"].Number();
    content.kanbanText = j["kanban"]["text"].String();
    if (j["kanban"]["type"].type() == Json::Type::Number) content.kanbanType = int(j["kanban"]["type"].Number());
    Log("ui local content: " + file.string() + " (" + content.snapshot + "; offline fixture, not live content)");
    return true;
}

void MenuFlow::MovieCall(const std::string& fn, const std::vector<UiValue>& args) { movie_.Invoke(fn.c_str(), args); }

// The native setup descriptor for a menu-table entry. INFERRED field mapping: +0x90 is the list type (setupMenu's
// first value; -1 = no list), and the five display bytes are the table's flags in setupMenu's value order
// (b98 dispNotice, b97 dispNews, b94 dispHelp, b95 dispKeyHelp, b96 dispInfo). +0x8C from menuType_ (1 title,
// 2 stage select, else the default setupMenu slot).
MenuDescriptor MenuFlow::Descriptor(const MenuDef& m, bool news) const {
    MenuDescriptor d;
    d.setupKind8C = m.menuType == 1 ? 1 : m.menuType == 2 ? 2 : 0;
    d.kind90 = m.listType;
    d.b98 = m.hasNotice, d.b97 = news, d.b94 = m.hasHelp, d.b95 = m.hasKeyHelp, d.b96 = m.hasInfo;
    return d;
}

void MenuFlow::Start(const std::string& scene) { Open(scene, false); }

void MenuFlow::Return() {
    if (hostScene_.empty()) return;
    Log("ui host screen " + hostScene_ + " returned");
    hostScene_.clear();
    Back();
}

void MenuFlow::Open(const std::string& scene, bool push) {
    auto sc = kScenes.find(scene);
    const std::string name = sc != kScenes.end() ? sc->second : scene;
    auto it = menus.find(name);
    if (it == menus.end()) {
        if (openScreen && openScreen(scene)) {  // a host screen (another movie) takes over; Return() resumes here
            if (push && !current_.empty()) stack_.push_back({current_, sel_});
            hostScene_ = scene;
            Log("ui host screen " + scene + " (from " + current_ + ")");
            return;
        }
        Log("ui scene " + scene + " is not rebuilt (no offline screen); staying in " + current_);
        if (playSe) playSe(10);  // SE_SYS_ERROR1 (ASSUMED feedback)
        return;
    }
    if (push && !current_.empty()) stack_.push_back({current_, sel_});
    current_ = name;
    sel_ = 0;
    for (size_t i = stack_.size(); i-- > 0;)  // returning to a menu on the stack restores its selection
        if (!push && stack_[i].first == name) {
            sel_ = stack_[i].second;
            stack_.resize(i);
            break;
        }
    const MenuDef& m = it->second;
    Log("ui open " + name + (push ? " (push)" : ""));
    MovieCall("SetSceneName", {UiValue::Str(name)});
    if (m.menuType == 1) {  // title
        MovieCall("setTitleButtonName", {UiValue::Str(At(m.labels, 0))});
        const MenuDescriptor d = Descriptor(m, false);
        ctl_.SetupForDescriptor(&d);  // 0xDBCFC0 -> 0xDBCAF0 setupTitle
        return;
    }
    if (m.menuType == 2) {
        OpenStageSelect(m);
        return;
    }
    OpenMenu(m);
}

void MenuFlow::OpenMenu(const MenuDef& m) {
    // movie: setupMenu(listType, dispBtn, dispNotice, dispNews, dispHelp, dispKeyHelp, dispInfo, dispSelectStage,
    // dispSelectTag); listType -1 shows no list (button menus have no useListType_).
    // News comes from the online service (out of scope): with no news the ticker stays hidden, as in the clone's
    // main menu (offline decision; the placeholder "Start online battle immediately" would show otherwise). A local
    // content file (--menu-content) can supply test text through the movie's own setters.
    const bool news = m.hasNews && !content.newsText.empty();
    // Native 0xDBC550: setupMenu(listType, buttons > 0 as a Number, dispNotice, dispNews, dispHelp, dispKeyHelp,
    // dispInfo, false, false), then setListTitleString and the controller's own virtual calls.
    const MenuDescriptor d = Descriptor(m, news);
    ctl_.SetupForDescriptor(&d);
    MovieCall("setTitleString", {UiValue::Str(m.title)});
    if (news) MovieCall("setNewsString", {UiValue::Str(content.newsText), UiValue::Num(content.newsSeconds)});
    if (m.hasNotice && !content.kanbanText.empty()) {
        // The movie's own notice API through the native wrappers: setNoticePictNum(-1) keeps the built-in signboard
        // art (another number loads the native image img://kanban<n>, not available offline); setNoticeString(text,
        // type) is followed by 0xDBE5B0's setKanbanSw / setKanban2Sw ((1,0) type 0, (1,1) type 1); dispKanban opens
        // the panel (flow-only call).
        ctl_.SetNoticePictNum(-1);
        ctl_.SetNoticeString(content.kanbanText.c_str(), content.kanbanType);
        MovieCall("dispKanban", {UiValue::Bool(true)});
        Log("ui local content: signboard (" + content.snapshot + ")");
    }
    for (int i = 0; i < int(m.labels.size()); ++i) {
        const int st = ButtonState(m, i);
        // Native 0xDBD790 setBtnInfo(i, label, text1, text2, isActive, isVisible, state, job, icon, bit): the state
        // is normalized (0x08 when inactive, 0x10 when visible and not hidden; setupBtn reads neither bit) and icon
        // is limited to 0..5, so the menu icons (frames 1..8) go through 0xDBDF20 setBtnIcon (0..8). INFERRED split.
        const int icon = ButtonIcon(m.labels[size_t(i)]);
        ctl_.SetBtnInfo(i, m.labels[size_t(i)].c_str(), "", "", !(st & kDisabled), !(st & kHidden), st, 0, 0, 0);
        if (icon > 0) ctl_.SetBtnIcon(i, icon);
    }
    if (!m.keyHelp.empty()) SetKeyHelp(m.keyHelp[0]);
    if (sel_ >= int(m.labels.size()) || (At(m.labels, sel_).empty())) sel_ = 0;
    const int st = ButtonState(m, sel_);
    if (st & kHidden) Move(1);
    Select(sel_);
}

void MenuFlow::OpenStageSelect(const MenuDef& m) {
    const MenuDescriptor d = Descriptor(m, false);
    ctl_.SetupForDescriptor(&d);  // 0xDBCFC0 -> 0xDBCBE0 setupStageSelect
    MovieCall("setTitleString", {UiValue::Str(m.title)});
    FillStagePage();
    if (!m.keyHelp.empty()) SetKeyHelp(m.keyHelp[0]);
    MovieCall("setDifficulty", {UiValue::Num(difficulty_)});
    if (sel_ >= PageCount()) sel_ = 0;
    Select(sel_);
}

// One page of the stage list: hsBeginPage(page 0-based, pages) clears the 11 buttons and syncs the "p / n" pager,
// then each stage of the page is filled. refreshStageSelect labels stage_select.right.buttons.button1..11 from
// btnInfo and calls setStage(selectBtnIndex) itself every frame.
void MenuFlow::FillStagePage() {
    MovieCall("hsBeginPage", {UiValue::Num(page_), UiValue::Num(Pages())});
    for (int i = 0; i < kPageSize; ++i) {
        const StageEntry* s = Stage(i);
        if (!s) continue;
        ctl_.SetBtnInfo(i, s->nameKey.c_str(), "", "", true, true, 0, 0, 0, 0);
        // setStageInfo(i 1-based, minutes, seconds, playerNum, stageWidth, picNo): formatString shows two digits,
        // so the time limit is split into minutes and seconds (PlayTime 900 -> 15 : 00).
        MovieCall("setStageInfo", {UiValue::Num(i + 1), UiValue::Num(s->playTime / 60), UiValue::Num(s->playTime % 60),
                              UiValue::Num(s->playerNum), UiValue::Num(s->size), UiValue::Num(s->picNo)});
    }
}

// Page Up / Down (and LB / RB, the mouse wheel through the movie's hsRequestPage -> SetParam "hsPage"): wraps, and
// the cursor keeps its index (clamped to the new page), as in the clone.
void MenuFlow::SetPage(int page) {
    const MenuDef* m = menus.count(current_) ? &menus.at(current_) : nullptr;
    if (!m || m->menuType != 2 || Pages() <= 1) return;
    page = ((page % Pages()) + Pages()) % Pages();
    if (page == page_) return;
    page_ = page;
    Log("ui stage page " + std::to_string(page_ + 1) + " / " + std::to_string(Pages()));
    if (playSe) playSe(0);  // SE_SYS_MOVE_CURSOR (ASSUMED)
    FillStagePage();
    Select(std::min(sel_, PageCount() - 1));
}

namespace {
// Visible text of a key-help segment: markup removed, spaces trimmed.
std::wstring Plain(const std::wstring& s) {
    std::wstring o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'<') {
            const size_t e = s.find(L'>', i);
            if (e == std::wstring::npos) break;
            i = e;
            continue;
        }
        o += s[i];
    }
    const size_t a = o.find_first_not_of(L' '), b = o.find_last_not_of(L' ');
    return a == std::wstring::npos ? std::wstring() : o.substr(a, b - a + 1);
}
}  // namespace

// The table's key help is one console string per screen (TXCKH: "<img button_x>Treasure Map <img button_a>Accept
// <img button_b>Back"). The PC build shows each pair as its own key-help button (the clone's main menu: X Treasure
// Map / Enter Accept / Esc Back, clickable, spaced by keyHelp.alignFunc), which are the per-button TXK strings
// (TXKXB00001, TXKAB00001, TXKBB00001). So each segment is mapped to the TXK<button>B string with the same text and
// the list goes to setKeyHelpString(str1..str5) (keyHelp.vpush). INFERRED from the captures; one wording differs and
// is mapped as the clone shows it (stage list: "Change Equipment" -> TXKYB00005 "Equip Item").
void MenuFlow::SetKeyHelp(const std::string& key) {
    std::vector<UiValue> parts;
    const std::wstring* full = strings ? strings->Find(key.size() > 1 && (key[0] == '#' || key[0] == '$') ? key.substr(1) : key) : nullptr;
    if (full) {
        const std::wstring tag = L"<img src='button_";
        std::vector<size_t> starts;
        for (size_t p = full->find(tag); p != std::wstring::npos; p = full->find(tag, p + 1)) starts.push_back(p);
        bool ok = !starts.empty() && starts.size() <= 5;
        for (size_t k = 0; ok && k < starts.size(); ++k) {
            const size_t b = starts[k] + tag.size();
            const size_t q = full->find(L'\'', b);
            if (q == std::wstring::npos || q - b != 1) { ok = false; break; }
            const char button = char(std::toupper(int((*full)[b])));
            const size_t end = k + 1 < starts.size() ? starts[k + 1] : full->size();
            const std::wstring text = Plain(full->substr(starts[k], end - starts[k]));
            std::string found;
            if (button == 'Y' && text == L"Change Equipment") found = "TXKYB00005";
            for (const std::string& c : strings->KeysWithPrefix(std::string("TXK") + button + "B"))
                if (found.empty() || c < found)
                    if (const std::wstring* t = strings->Find(c); t && Plain(*t) == text && t->find(L"button_" + std::wstring(1, wchar_t(std::tolower(button))) + L"'") != std::wstring::npos)
                        found = found.empty() || c < found ? c : found;
            if (found.empty()) ok = false;
            else parts.push_back(UiValue::Str("#" + found));
        }
        if (!ok) parts.clear();
        // keyHelp places str1 rightmost (alignFunc lays the list out right to left); the clone reads left to right
        // in the console string's order (Y Equip Item, Enter Accept, Esc Back), so the list goes in reversed.
        std::reverse(parts.begin(), parts.end());
    }
    // A single string goes through the native wrapper (0xDBE2C0, one value); the PC per-button list (2..5 values)
    // has no recovered native caller and is a flow-only call (INFERRED from the clone).
    if (parts.size() <= 1) ctl_.SetKeyHelpString(parts.empty() ? key.c_str() : parts[0].s.c_str());
    else MovieCall("setKeyHelpString", parts);
}

void MenuFlow::Select(int i) {
    sel_ = i;
    const MenuDef& m = menus.at(current_);
    if (m.menuType == 2) {
        MovieCall("selectStage", {UiValue::Num(i)});
        if (m.help.size() > size_t(i)) ctl_.SetHelpString(m.help[size_t(i)].c_str());
        const StageEntry* st = Stage(i);
        Log("ui select " + current_ + " stage " + std::to_string(i) + " " + (st ? st->file : std::string("?")));
        return;
    }
    if (m.menuType == 1) return;
    MovieCall("selectBtn", {UiValue::Num(i)});
    if (m.hasHelp && i < int(m.help.size())) ctl_.SetHelpString(m.help[size_t(i)].c_str());
    Log("ui select " + current_ + " " + std::to_string(i) + " " + At(m.labels, i));
}

void MenuFlow::Move(int dir) {
    const MenuDef& m = menus.at(current_);
    const int n = m.menuType == 2 ? PageCount() : int(m.labels.size());
    if (n <= 0) return;
    int i = sel_;
    for (int tries = 0; tries < n; ++tries) {
        i = (i + dir + n) % n;  // wraps (ASSUMED)
        if (m.menuType == 2) break;
        const int st = ButtonState(m, i);
        if (!(st & kHidden) && !m.labels[size_t(i)].empty()) break;
    }
    if (i == sel_) return;
    if (playSe) playSe(0);  // SE_SYS_MOVE_CURSOR (the movies' own callCursorSe uses this id)
    Select(i);
}

void MenuFlow::ReturnFromMatch() {
    if (current_.empty() || !menus.count(current_) || menus.at(current_).menuType != 2) return;
    if (page_ != 0) {
        page_ = 0;
        FillStagePage();
    }
    Select(0);
}

// The stage list is a two-column grid filled column-major (buttons 1..6 left, 7..11 right). Compared with Happy Clone
// (2026-11-02, v3_stage_*.png): Up / Down move within a column; Down at the bottom of the left column turns to the
// next page at the top (Ketchup Avenue -> Forest), Up at the top turns back to the bottom (Forest -> Ketchup Avenue);
// Right from Rainbow is Snowman. OBSERVED for those; the right column's page turns and Right / Left at rows the other
// column lacks follow the same rule (INFERRED).
void MenuFlow::GridMove(int code) {
    constexpr int kRows = 6;  // left column height
    auto colOf = [&](int i) { return i < kRows ? 0 : 1; };
    auto rowOf = [&](int i) { return i < kRows ? i : i - kRows; };
    auto indexAt = [&](int col, int row) { return col == 0 ? row : kRows + row; };
    auto colSize = [&](int col) {  // buttons in that column on the current page
        const int n = PageCount();
        return col == 0 ? std::min(n, kRows) : std::max(0, n - kRows);
    };
    const int col = colOf(sel_), row = rowOf(sel_);
    int target = sel_;
    if (code == 40 || code == 38) {  // down / up
        const int next = row + (code == 40 ? 1 : -1);
        if (next >= 0 && next < colSize(col)) {
            target = indexAt(col, next);
        } else if (Pages() > 1) {
            SetPage(page_ + (code == 40 ? 1 : -1));
            const int size = colSize(col) > 0 ? colSize(col) : colSize(0);
            const int c = colSize(col) > 0 ? col : 0;
            Select(indexAt(c, code == 40 ? 0 : size - 1));
            return;
        }
    } else {  // right / left: the other column, same row (clamped to its length)
        const int other = code == 39 ? 1 : 0;
        if (other != col && colSize(other) > 0) target = indexAt(other, std::min(row, colSize(other) - 1));
    }
    if (target == sel_) return;
    if (playSe) playSe(0);  // SE_SYS_MOVE_CURSOR
    Select(target);
}

void MenuFlow::Back() {
    if (stack_.empty()) return;
    const auto [name, sel] = stack_.back();
    stack_.pop_back();
    current_.clear();
    auto it = std::find_if(kScenes.begin(), kScenes.end(), [&](const auto& p) { return p.second == name; });
    Open(it != kScenes.end() ? it->first : name, false);
    sel_ = sel;
    Select(sel_);
}

void MenuFlow::Act(const std::string& action, const std::string& se) {
    if (playSe) {
        const int id = SeActToSys(se);
        if (id >= 0) playSe(id);
    }
    Log("ui action " + current_ + "[" + std::to_string(sel_) + "] " + (action.empty() ? "(none)" : action));
    // Skirmish asks first whether to play the tutorial (Happy Clone, 2026-11-02: TXCDI00129 Yes / No on Single Player
    // -> Skirmish Mode; Yes -> the Tutorial menu, No -> the difficulty menu). Shown until the tutorial is done
    // (INFERRED: the clone's account had not played it).
    if (action == "NSC[1]vsc_comlevel" && current_ == "singlemode" && !tutorialDone && confirm &&
        confirm("$TXCDI00129", [this](bool yes) { Open(yes ? "vsc_tut" : "vsc_comlevel", true); }))
        return;
    if (action.rfind("NSC[1]", 0) == 0) return Open(action.substr(6), true);
    if (action.rfind("RTN[1]", 0) == 0) {
        const std::string target = action.substr(6);
        auto sc = kScenes.find(target);
        const std::string name = sc != kScenes.end() ? sc->second : target;
        const bool onStack = std::any_of(stack_.begin(), stack_.end(), [&](const auto& p) { return p.first == name; });
        current_.clear();
        if (!onStack) stack_.clear();
        return Open(target, false);
    }
    if (action.rfind("BTN[", 0) == 0) {
        const int n = std::atoi(action.c_str() + 4);
        if (n == 0) return Back();
        if (current_ == "comlevel") {  // Easy / Normal / Hard -> the skirmish stage list
            difficulty_ = n - 1;       // movie setDifficulty: 0 Easy, 1 Normal, 2 Hard
            return Open("commenu", true);
        }
        if (current_ == "commenu" && launch)
            if (const StageEntry* st = Stage(n - 1)) return launch(*st, difficulty_);
    }
    Log("ui action not available offline: " + action);
}

void MenuFlow::Key(int code, bool down) {
    if (!down || current_.empty()) return;
    const MenuDef& m = menus.at(current_);
    const bool accept = code == 13 || code == 96 || code == 32 || code == 106;  // Enter / A / Space / Start
    const bool cancel = code == 27 || code == 97 || code == 8;                  // Esc / B / Backspace
    if (m.menuType == 1) {
        if (accept && pendingTime_ < 0) {
            if (playSe) playSe(SeActToSys(At(m.seA, 0)));
            MovieCall("pushTitleButton", {});
            pending_ = At(m.inA, 0);
            pendingTime_ = std::max(0.0f, m.waitTime);
        }
        return;
    }
    if (m.menuType == 2) {  // Page Up / Down, LB / RB
        if (code == 33 || code == 100) return SetPage(page_ - 1);
        if (code == 34 || code == 103) return SetPage(page_ + 1);
        if (code >= 37 && code <= 40) return GridMove(code);
    }
    if (code == 38 || code == 37) return Move(-1);
    if (code == 40 || code == 39) return Move(1);
    if (accept) {
        if (m.menuType == 2) return Act("BTN[" + std::to_string(sel_ + 1) + "]", "SE_ACT_OK");
        const int st = ButtonState(m, sel_);
        if (st & kDisabled) {
            if (playSe) playSe(10);  // SE_SYS_ERROR1 (ASSUMED)
            return;
        }
        MovieCall("pushBtn", {UiValue::Num(sel_)});
        return Act(At(m.inA, sel_), At(m.seA, sel_));
    }
    if (cancel) {
        const std::string b = At(m.inB, sel_);
        return Act(b.empty() ? "BTN[0]" : b, At(m.seB, sel_).empty() ? "SE_ACT_CANCEL" : At(m.seB, sel_));
    }
}

// ------------------------------------------------------------------------------------------------ result screen

bool ResultScreen::Load(const fs::path& file) {
    std::FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) return false;
    std::string text;
    char buf[4096];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    std::fclose(f);
    const Json j = Json::Parse(text);
    winner = j["winner"].String(), team = j["team"].String();
    for (const auto& x : j["fighters"].Items()) {
        Row r;
        r.name = x["name"].String(), r.team = x["team"].String();
        r.level = int(x["level"].Number(1)), r.kills = int(x["kills"].Number()), r.deaths = int(x["deaths"].Number());
        r.towers = int(x["towers"].Number()), r.player = x["player"].Bool();
        r.exp = float(x["exp"].Number()), r.nextExp = float(x["nextExp"].Number()), r.cls = x["class"].String();
        rows_.push_back(r);
    }
    return true;
}

void ResultScreen::Call(const std::string& fn, const std::vector<As2Value>& args) {
    std::string a;
    for (const auto& v : args) a += (a.empty() ? "" : ", ") + vm_.ToString(v);
    if (log) log("result call " + fn + "(" + a + ")");
    vm_.CallMethod(As2Value::Obj(vm_.ClipObject(player_.Root())), fn, args);
}

int ResultScreen::ScreenMode() const {
    const char* e = std::getenv("HW_RESULT_MODE");  // research override
    return e ? std::atoi(e) : screenMode;
}

void ResultScreen::Start() {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    vm_.Set(root, "menuMode", As2Value::Num(0));    // score result (setTitleText: $TXMRT00001 "Result")
    vm_.Set(root, "screenMode", As2Value::Num(ScreenMode()));  // openScreen: label a<mode>
    vm_.Set(root, "isHistory", As2Value::Bool(false));
    Call("SetSceneName", {As2Value::Str("result")});
    Call("setTeamTag", {As2Value::Str(""), As2Value::Str(""), As2Value::Bool(team == "Black")});
    int own = 0, other = 0;
    for (const Row& r : rows_) {
        const bool mine = r.team == team;
        const int no = mine ? ++own : ++other;  // rank within the team (1 shows as MVP)
        const int i = mine ? no : 15 + no;      // refreshScreen reads rows 1..30 (gamerTagList[i + 1])
        // setPlayer(i, gamerTag, score, level, kills, deaths, no, isPlayer)
        Call("setPlayer", {As2Value::Num(i), As2Value::Str(r.name), As2Value::Num(0), As2Value::Num(r.level),
                           As2Value::Num(r.kills), As2Value::Num(r.deaths), As2Value::Num(no), As2Value::Bool(r.player)});
    }
    Call("setPlayerNum", {As2Value::Num(std::max(own, other))});
    // Compared with Happy Clone (2026-11-02, v3_result*.png): the original opens on "Total" (character, overall score,
    // EXP bar, quests), which none of the movie's screen modes draws (composed natively, not recovered). Our
    // screenMode 1 content is the original's third page, Scoreboard, but the movie lights the second tab (Class) for
    // it; the native call that lights the tab is not recovered (setPageAndPlayerNum's page does not change it).
    Call("setPageAndPlayerNum", {As2Value::Num(1), As2Value::Num(std::max(own, other))});
    // The movie's own page entry (r0init / r1init / r2init): menuMode 0, SceneName "sc_result", setTitle(),
    // screenMode, then the root timeline plays from "start" (which opens the page).
    // Total / Class pages (docs/NATIVE_UI_REQUESTS_1_5.md section 3, D3D050): 16 Numbers each to
    // setResultInfoTotal / Warrior / Cleric / Mage: lScore, kScore, sScore, tScore, kCnt, dCnt, aRanking, kRanking,
    // sRanking, tRanking, cRanking, dRanking, aScore, level, culExp, nexExp. Offline: no score system (scores 0,
    // as the clone's idle player showed); kill / death counts and their ranks among all fighters are real; the
    // class pages carry the player's numbers on its base class only (the others 0 / last rank).
    const Row* me = nullptr;
    for (const Row& r : rows_) if (r.player) me = &r;
    if (me) {
        const int n = int(rows_.size());
        auto rankBy = [&](auto key, bool high) {
            int rank = 1;
            for (const Row& r : rows_)
                if (&r != me && (high ? key(r) > key(*me) : key(r) < key(*me))) ++rank;
            return rank;
        };
        const int kRank = rankBy([](const Row& r) { return r.kills; }, true);
        const int dRank = rankBy([](const Row& r) { return r.deaths; }, false);  // fewer deaths ranks higher
        auto info = [&](bool mine) {
            std::vector<As2Value> v;
            const double k = mine ? me->kills : 0, d = mine ? me->deaths : 0;
            for (double x : {0.0, 0.0, 0.0, 0.0, k, d, double(n), double(n), double(n), double(n),
                             double(mine ? kRank : n), double(mine ? dRank : n), 0.0, double(me->level),
                             double(me->exp), double(me->nextExp)})
                v.push_back(As2Value::Num(x));
            return v;
        };
        const std::string base = me->cls == "berserker" ? "warrior" : me->cls == "engineer" ? "cleric"
                               : me->cls == "sylph" ? "mage" : me->cls;
        Call("setResultInfoTotal", info(true));
        Call("setResultInfoWarrior", info(base == "warrior"));
        Call("setResultInfoCleric", info(base == "cleric"));
        Call("setResultInfoMage", info(base == "mage"));
        Call("clearQuest", {});
        Call("setQuestSucsessNum", {As2Value::Num(0)});  // no quest service offline
    }
    // The Total page's "<rank> / <n>" uses _root.playerNum: every participant (the clone: 30th / 30).
    Call("setPlayerNum", {As2Value::Num(double(rows_.size()))});
    Call("r" + std::to_string(ScreenMode()) + "init", {});
    Call("setRank", {As2Value::Num(-1), As2Value::Num(-1)});  // disabled path (D3BC00): rank widgets hidden
    Call("setRankBar", {As2Value::Num(-1), As2Value::Num(-1)});
    if (log) log("result " + std::string(winner == "draw" ? "draw" : winner == team ? "win" : "lose") + " (" + winner + ")");
}

void ResultScreen::Frame(float) {
    vm_.CallMethod(As2Value::Obj(vm_.ClipObject(player_.Root())), "refreshScreen", {});  // per frame (INFERRED)
}

void ResultScreen::Key(int code, bool down) {
    if (!down || closing_) return;
    if (code == 13 || code == 96 || code == 27 || code == 97 || code == 32 || code == 106) {
        closing_ = true;
        if (playSe) playSe(code == 27 || code == 97 ? 2 : 1);  // SE_SYS_CANCEL / SE_SYS_OK
        if (log) log("result closed");
        if (done) done();
    }
}

void MenuFlow::Frame(float dt) {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    // The controller owns the selection: the menu's own "start" frame calls _root.selectBtn(1) (sprite 710 frame 1),
    // while the clone shows the first button selected, so the native selection is re-applied (INFERRED).
    if (auto it = menus.find(current_); it != menus.end() && it->second.menuType != 1 && pendingTime_ < 0 &&
                                        int(vm_.ToNumber(vm_.Get(root, "selectBtnIndex"))) != sel_)
        vm_.CallMethod(root, "selectBtn", {As2Value::Num(sel_)});
    vm_.CallMethod(root, "refreshScreen", {});  // per frame (INFERRED: no movie code calls it); unlogged per frame
    // Native SceneModeState poll (MenuController). The flow does not set the native action field f1E8, so a 2000.0
    // sentinel takes the default path; the result is logged when it changes. Acting on cases 1/2/4 belongs to the
    // scene transition work (case 1 = dispKanbanPict(false) + closeScene).
    const auto path = ctl_.PollSceneModeState(dt);
    if (path != lastScenePath_) {
        static const char* const kPath[] = {"read failed", "not sentinel", "case 1", "reset", "lazy global", "out of range"};
        Log(std::string("ui scene mode state: ") + kPath[int(path)]);
        lastScenePath_ = path;
    }
    if (pendingTime_ >= 0) {
        pendingTime_ -= dt;
        if (pendingTime_ < 0) {
            const std::string a = pending_;
            pending_.clear();
            Act(a, "");
        }
    }
}

}  // namespace hw
