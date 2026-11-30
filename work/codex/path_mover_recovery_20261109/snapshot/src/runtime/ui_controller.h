// Native screen-controller bridge for the original GFx menu movies: the calls the game makes INTO a movie
// (setupMenu, setBtnInfo, setListTitleString, ...) and its SceneModeState poll, reproduced from the recovered
// native code (Codex: docs/UI_CONTROLLER_RECOVERY.md, evidence work/codex/ui_controller/*.txt and
// work/codex/stub_resolver/output/ui_controller/*.asm; RVAs below are in HappyWars.analysis.pe).
//
// Field names are offsets of the native controller object because their meanings are not recovered yet
// (f3C = this+0x3C, ...). Every behaviour here is read from instructions; the few assumptions are marked ASSUMED.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hw {

class As2Vm;
class SgfxPlayer;

// A GFx value as the native wrapper builds it. Type codes are the ones the setters store at value+4:
// 0xBDC840 stores 2 (Bool), 0xC20B10 stores 3 (Number), 0xBBAC40 stores 4 (String).
struct UiValue {
    enum class Type : int { Undefined = 0, Null = 1, Bool = 2, Number = 3, String = 4, Object = 6 } type = Type::Undefined;
    bool b = false;
    double n = 0;
    std::string s;
    bool nullString = false;  // String built from a null char* (native SetString(nullptr))

    static UiValue Bool(bool v) { UiValue x; x.type = Type::Bool; x.b = v; return x; }
    static UiValue Num(double v) { UiValue x; x.type = Type::Number; x.n = v; return x; }
    static UiValue Str(const std::string& v) { return Str(v.c_str()); }
    static UiValue Str(const char* v) {
        UiValue x;
        x.type = Type::String;
        if (v) x.s = v; else x.nullString = true;
        return x;
    }
};

// The movie side of the bridge: Invoke = the movie object's vtable +0x5C call (method name, value array, count);
// GetVariable = vtable +0x44 (used for SceneModeState). Implemented by a mock in tests and by As2UiMovie in game.
class UiMovie {
public:
    virtual ~UiMovie() = default;
    virtual bool Invoke(const char* method, const std::vector<UiValue>& args) = 0;
    virtual bool GetVariable(const char* path, UiValue& out) = 0;
};

// Our AS2 VM running an original movie: Invoke calls _root.<method>, GetVariable reads a dotted path from _root.
// Every movie call of the menu flow goes through Invoke, native-wrapped (MenuController) or flow-only (MenuFlow), so
// both share one contract and one log line format: "ui call method(arg, ...)" (args as the AS2 VM prints them).
class As2UiMovie : public UiMovie {
public:
    As2UiMovie(As2Vm& vm, SgfxPlayer& player) : vm_(vm), player_(player) {}
    bool Invoke(const char* method, const std::vector<UiValue>& args) override;
    bool GetVariable(const char* path, UiValue& out) override;
    std::function<void(const std::string&)> log;  // optional: one line per Invoke

private:
    As2Vm& vm_;
    SgfxPlayer& player_;
};

// The setup descriptor (its native pointer argument). Fields read by 0xDBC550 and dispatcher 0xDBCFC0.
struct MenuDescriptor {
    int32_t setupKind8C = 0;  // +0x8C: 1 title, 2 stage, 3 tag, 4 difficulty dialog, 5 login bonus
    int32_t kind90 = 0;  // +0x90: 0/1 -> title branch, 2/3 -> other slots; also setupMenu value 0
    uint8_t b94 = 0, b95 = 0, b96 = 0, b97 = 0, b98 = 0;
};

// One cached button record at this+0x250 + index*0x14 (setBtnInfo / setBtnString).
struct UiButtonRecord {
    std::optional<std::string> a, b, c;  // +0x0/+0x4/+0x8 string pointers (nullopt = null pointer)
    uint8_t boolA = 0, boolB = 0;        // +0xC, +0xD
    int32_t flags = 0;                   // +0x10, after normalization
};

class MenuController {
public:
    MenuController(UiMovie* movie, int buttonCount);  // movie = this+0x244 (may be null), buttonCount = this+0x48

    // Setup calls. arg = the native pointer argument (must be non-null; the setup* movie calls send no values).
    void SetupMenu(const MenuDescriptor* desc);  // 0xDBC550 (vftable slot 8 in 21 classes, slot 10 in one)
    void SetupTitle(const void* arg);            // 0xDBCAF0
    void SetupStageSelect(const void* arg);      // 0xDBCBE0
    void SetupTagSelect(const void* arg);        // 0xDBCCF0
    void SetupDifficultyDlg(const void* arg);    // 0xDBCDE0
    void SetupLoginBonus(const void* arg);       // 0xDBCED0
    void SetupLoginBonusStateOnly(const void* arg);  // 0xD90050, one concrete controller override
    void SetupForDescriptor(const MenuDescriptor* desc, bool loginBonusStateOnly = false);  // 0xDBCFC0

    // Button / list / help-text helpers (exact argument order and validation; null char* allowed where native allows).
    void SetBtnInfo(int index, const char* a, const char* b, const char* c, bool boolA, bool boolB, int32_t flags,
                    int32_t value0to24, int32_t value0to5, uint32_t number);                            // 0xDBD790
    void SetBtnString(int index, const char* a, const char* b, const char* c);                         // 0xDBDAF0
    void SetBtnIcon(int index, int32_t icon);                                                          // 0xDBDF20
    void SetListInfo(int32_t a1, int32_t a2, int32_t a3, const char* s4, int32_t a5, const char* s6, int32_t a7,
                     int32_t a8);                                                                      // 0xDBE080
    void SetKeyHelpString(const char* s);                                                              // 0xDBE2C0
    void SetHelpString(const char* s);                                                                 // 0xDBE490
    void SetNoticeString(const char* s, int32_t value);                                                // 0xDBEA20
    void SetNoticePictNum(int32_t value);                                                              // 0xDBEB70
    void SetNewsScrollSpeed(float speed);                                                              // 0xDBEC90
    void SetListTitleString(const char* a, const char* b, const char* c);                              // 0xDBEDB0

    // SceneModeState poll (protected code 0x29A81FC -> continuation 0xDC0EAC -> 0xDC126A -> 0xDC128B).
    // arg = the enclosing routine's float argument [ebp+8], stored at +0x38 when f1F0 is set.
    enum class ScenePath { ReadFailed, NotSentinel, Case1, Reset, LazyGlobal, OutOfRange };
    ScenePath PollSceneModeState(float arg);
    static constexpr double kSceneSentinel = 2000.0;  // RVA 0x13F4010: 00 00 00 00 00 40 9F 40

    // Screen overrides / unresolved native calls, logged to `native` in call order. Hooks are optional.
    std::function<void(const MenuDescriptor*)> virt20;  // DBCFC0 default; absent override uses recovered SetupMenu
    std::function<void()> virt90, virt8C;            // controller vtable +0x90 / +0x8C
    std::function<void(int32_t)> helperDBEF00;       // 0xDBEF00(this+0x44)
    std::function<void()> sceneCase35;                // unresolved SceneModeState cases 3/5 (0xDC118E)
    std::vector<std::string> native;

    // Native object fields (offsets). Initial values ASSUMED zero (the constructor is not recovered).
    UiMovie* movie = nullptr;  // +0x244
    float f38 = 0;
    int32_t f3C = 0, f40 = 0, f44 = 0, f48 = 0, f4C = 0, f50 = 0, f54 = 0, f68 = 0, f6C = 0, f1E8 = 0;
    uint8_t f1F0 = 0, f1F1 = 0, f1F3 = 0, f1F4 = 0;
    uint8_t f1FC = 0, f1FD = 0, f1FE = 0, f1FF = 0, f200 = 0, f201 = 0, f202 = 0, f203 = 0, f204 = 0;
    std::vector<UiButtonRecord> buttons;  // +0x250, f48 records

private:
    void Call(const char* method, const std::vector<UiValue>& args);
    void Native(const std::string& what) { native.push_back(what); }
};

// Mock-movie regression of the whole contract: call order, argument types/values and state changes.
// Prints one line per check; returns the number of failures.
int RunUiControllerSelfTest();

}  // namespace hw
