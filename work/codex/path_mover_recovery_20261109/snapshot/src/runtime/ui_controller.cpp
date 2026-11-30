// Native screen-controller bridge (see ui_controller.h). Each function cites the recovered instructions it follows.
#include "ui_controller.h"

#include <cmath>
#include <cstdio>
#include <limits>

#include "as2.h"
#include "sgfx_player.h"

namespace hw {

// ---------------------------------------------------------------------------------------------- AS2 movie adapter

static As2Value ToAs2(const UiValue& v) {
    switch (v.type) {
        case UiValue::Type::Bool: return As2Value::Bool(v.b);
        case UiValue::Type::Number: return As2Value::Num(v.n);
        case UiValue::Type::String: return As2Value::Str(v.s);  // a null char* arrives as "" (ASSUMED)
        case UiValue::Type::Null: return As2Value::Null();
        default: return {};
    }
}

bool As2UiMovie::Invoke(const char* method, const std::vector<UiValue>& args) {
    if (log) {
        std::string a;
        for (size_t i = 0; i < args.size(); ++i) a += (i ? ", " : "") + vm_.ToString(ToAs2(args[i]));
        log(std::string("ui call ") + method + "(" + a + ")");
    }
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    const As2Value fn = vm_.Get(root, method);
    if (!fn.IsObject() || !fn.o->function) return false;  // GFx Invoke fails when the method does not exist
    std::vector<As2Value> a;
    a.reserve(args.size());
    for (const UiValue& v : args) a.push_back(ToAs2(v));
    vm_.Call(fn, root, a);
    return true;
}

bool As2UiMovie::GetVariable(const char* path, UiValue& out) {
    As2Value v = As2Value::Obj(vm_.ClipObject(player_.Root()));
    std::string p = path;
    if (p.rfind("_root.", 0) == 0) p = p.substr(6);
    for (size_t pos = 0; pos <= p.size();) {
        const size_t dot = p.find('.', pos);
        v = vm_.Get(v, p.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos));
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    out = {};
    switch (v.type) {
        case As2Value::Type::Undefined: return false;
        case As2Value::Type::Null: out.type = UiValue::Type::Null; break;
        case As2Value::Type::Bool: out = UiValue::Bool(v.b); break;
        case As2Value::Type::Number: out = UiValue::Num(v.n); break;
        case As2Value::Type::String: out = UiValue::Str(v.s.c_str()); break;
        case As2Value::Type::Object: out.type = UiValue::Type::Object; break;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------- controller

MenuController::MenuController(UiMovie* m, int buttonCount) : movie(m), f48(buttonCount) {
    buttons.resize(buttonCount > 0 ? size_t(buttonCount) : 0);
}

void MenuController::Call(const char* method, const std::vector<UiValue>& args) {
    movie->Invoke(method, args);  // native ignores the result (only releases the returned wrapper)
}

// 0xDBC550. Early-outs: movie (this+0x244) null, descriptor null. The flag bytes are only ever SET here.
void MenuController::SetupMenu(const MenuDescriptor* d) {
    if (!movie || !d) return;
    f3C = 0;    // 0xDBC5DF
    f40 = -1;   // 0xDBC5EC
    if (f48 > 0) f1FC = 1;                    // 0xDBC5F9
    if (d->kind90 == 0) f1FD = 1;             // 0xDBC60F
    if (d->kind90 == 1) f1FD = 1;             // 0xDBC628
    if (d->kind90 == 2) f1FE = 1, f1FF = 1;   // 0xDBC641 / 0xDBC65A
    if (d->kind90 == 3) f1FE = 1, f1FF = 1;   // 0xDBC673 / 0xDBC68C
    if (d->b98) f200 = 1;
    if (d->b97) f201 = 1;
    if (d->b94) f203 = 1;
    if (d->b95) f204 = 1;
    if (d->b96) f202 = 1;
    // Nine values at ebp-0xA4 (0x10 bytes each): 0xDBC72C .. 0xDBC804.
    std::vector<UiValue> v{UiValue::Num(double(d->kind90)), UiValue::Num(double(f1FC)), UiValue::Bool(f200 != 0),
                            UiValue::Bool(f201 != 0),        UiValue::Bool(f203 != 0),  UiValue::Bool(f204 != 0),
                            UiValue::Bool(f202 != 0),        UiValue::Bool(false),      UiValue::Bool(false)};
    if (f1FD) f4C = f68;  // 0xDBC80F
    if (f1FF) f50 = f68;  // 0xDBC832
    if (f1FE) f54 = f68;  // 0xDBC855
    Call("setupMenu", v);  // 0xDBC8CA, count 9
    // Title (0xDBC905): only when f1FD is set does +0x90 choose a key; otherwise the title is "" (0x1139B5B4).
    // f1FD is sticky, so a kind-3 menu after a kind-0 one on the same controller still takes the key branch.
    const char* title = f1FD ? (d->kind90 == 0 ? "$TXMLO00016" /*0x113E6A88*/ : "$TXCNA01003" /*0x113ED39C*/) : "";
    // Values 1 and 2 are "" on both sides of the f1FE / f1FF branches (0xDBC97C .. 0xDBC9CC).
    Call("setListTitleString", {UiValue::Str(title), UiValue::Str(""), UiValue::Str("")});  // 0xDBCA29, count 3
    Native("vcall+0x90");  // 0xDBCA72
    if (virt90) virt90();
    Native("vcall+0x8C");  // 0xDBCA88
    if (virt8C) virt8C();
    Native("0xDBEF00(" + std::to_string(f44) + ")");  // 0xDBCAA0, this+0x44
    if (helperDBEF00) helperDBEF00(f44);
}

// 0xDBCAF0 / 0xDBCBE0 / 0xDBCCF0: movie and argument must be non-null; zero movie values; state written after.
void MenuController::SetupTitle(const void* arg) {
    if (!movie || !arg) return;
    Call("setupTitle", {});
    f3C = 1;
    f40 = -1;
}

void MenuController::SetupStageSelect(const void* arg) {
    if (!movie || !arg) return;
    Call("setupStageSelect", {});
    f3C = 2;
    f40 = -1;
    Native("vcall+0x90");  // 0xDBCCB6
    if (virt90) virt90();
    Native("vcall+0x8C");  // 0xDBCCC6
    if (virt8C) virt8C();
}

void MenuController::SetupTagSelect(const void* arg) {
    if (!movie || !arg) return;
    Call("setupTagSelect", {});
    f3C = 3;
    f40 = -1;
}

void MenuController::SetupDifficultyDlg(const void* arg) {  // 0xDBCDE0
    if (!movie || !arg) return;
    Call("setupDifficultyDlg", {});
    f3C = 4;
    f40 = -1;
}

void MenuController::SetupLoginBonus(const void* arg) {  // 0xDBCED0
    if (!movie || !arg) return;
    Call("setupLoginBonus", {});
    f3C = 5;
    f40 = -1;
}

void MenuController::SetupLoginBonusStateOnly(const void* arg) {  // 0xD90050 override in vftable 0x13F27F8
    if (!movie || !arg) return;
    f3C = 5;
    f40 = -1;
}

// 0xDBCFC0: descriptor +0x8C selects virtual slots +0x24 through +0x34. Twenty-one setupMenu vtables map
// those slots to the five helpers above; one controller overrides the last slot with 0xD90050.
void MenuController::SetupForDescriptor(const MenuDescriptor* d, bool loginBonusStateOnly) {
    if (!movie || !d) return;
    f3C = -1;
    switch (d->setupKind8C) {
        case 1: SetupTitle(d); break;
        case 2: SetupStageSelect(d); break;
        case 3: SetupTagSelect(d); break;
        case 4: SetupDifficultyDlg(d); break;
        case 5:
            if (loginBonusStateOnly) SetupLoginBonusStateOnly(d);
            else SetupLoginBonus(d);
            break;
        default:
            Native("vcall+0x20");
            if (virt20) virt20(d);
            else SetupMenu(d);  // +0x20 in each of the 21 concrete controller tables
            break;
    }
}

static std::optional<std::string> Ptr(const char* s) { return s ? std::optional<std::string>(s) : std::nullopt; }

// 0xDBD790, ret 0x28.
void MenuController::SetBtnInfo(int index, const char* a, const char* b, const char* c, bool boolA, bool boolB,
                                int32_t flags, int32_t value0to24, int32_t value0to5, uint32_t number) {
    if (!movie) return;
    if (!a && !b) return;                           // 0xDBD7D5: at least one of stringA / stringB
    if (index < 0 || index >= f48) return;          // 0xDBD7E6
    if (value0to24 < 0 || value0to24 >= 0x19) return;  // 0xDBD7FF
    if (value0to5 < 0 || value0to5 >= 6) return;    // 0xDBD810
    if (boolA) flags &= ~0x08; else flags |= 0x08;  // 0xDBD821
    if (boolB) flags |= 0x10; else flags &= ~0x10;  // 0xDBD83D
    if ((flags & 0x80) || (flags & 0x100)) flags &= ~0x10;  // 0xDBD859
    std::vector<UiValue> v{UiValue::Num(double(index)), UiValue::Str(a), UiValue::Str(b), UiValue::Str(c),
                            UiValue::Bool(boolA), UiValue::Bool(boolB), UiValue::Num(double(flags)),
                            UiValue::Num(double(value0to24)), UiValue::Num(double(value0to5)),
                            UiValue::Num(double(number))};  // last one through fild qword: unsigned 32-bit
    UiButtonRecord& r = buttons[size_t(index)];  // cached before the movie call (0xDBD987 .. 0xDBDA04)
    r.a = Ptr(a), r.b = Ptr(b), r.c = Ptr(c);
    r.boolA = boolA, r.boolB = boolB, r.flags = flags;
    Call("setBtnInfo", v);  // count 10
}

// 0xDBDAF0, ret 0x10. Updates only the three cached strings.
void MenuController::SetBtnString(int index, const char* a, const char* b, const char* c) {
    if (!movie) return;
    if (!a && !b) return;
    if (index < 0 || index >= f48) return;
    std::vector<UiValue> v{UiValue::Num(double(index)), UiValue::Str(a), UiValue::Str(b), UiValue::Str(c)};
    UiButtonRecord& r = buttons[size_t(index)];
    r.a = Ptr(a), r.b = Ptr(b), r.c = Ptr(c);
    Call("setBtnString", v);
}

// 0xDBDF20, ret 8. Icon range 0..8 inclusive (cmp 8; jle at 0xDBDF75).
void MenuController::SetBtnIcon(int index, int32_t icon) {
    if (!movie) return;
    if (index < 0 || index >= f48) return;
    if (icon < 0 || icon > 8) return;
    Call("setBtnIcon", {UiValue::Num(double(index)), UiValue::Num(double(icon))});
}

// 0xDBE080, ret 0x20: values (a1, a1, a2, a3, a7, s4, a5, s6, a8); a1 in 0..29; strings unchecked.
void MenuController::SetListInfo(int32_t a1, int32_t a2, int32_t a3, const char* s4, int32_t a5, const char* s6,
                                 int32_t a7, int32_t a8) {
    if (!movie) return;
    if (a1 < 0 || a1 >= 0x1E) return;
    Call("setListInfo", {UiValue::Num(double(a1)), UiValue::Num(double(a1)), UiValue::Num(double(a2)),
                         UiValue::Num(double(a3)), UiValue::Num(double(a7)), UiValue::Str(s4),
                         UiValue::Num(double(a5)), UiValue::Str(s6), UiValue::Num(double(a8))});
}

void MenuController::SetKeyHelpString(const char* s) {  // 0xDBE2C0, ret 4
    if (!movie || !s) return;
    Call("setKeyHelpString", {UiValue::Str(s)});
}

void MenuController::SetHelpString(const char* s) {  // 0xDBE490, ret 4
    if (!movie || !s) return;
    Call("setHelpString", {UiValue::Str(s)});
}

void MenuController::SetNoticeString(const char* s, int32_t value) {  // 0xDBEA20, ret 8
    if (!movie || !s) return;
    Call("setNoticeString", {UiValue::Str(s), UiValue::Num(double(value))});
    Native("0xDBE5B0(" + std::to_string(value) + ")");  // 0xDBEB3D, after the movie call
    // 0xDBE5B0: the native helper always sends both one-number calls in this order.
    const double sw1 = value == 0 || value == 1 ? 1.0 : 0.0;
    const double sw2 = value == 1 ? 1.0 : 0.0;
    Call("setKanbanSw", {UiValue::Num(sw1)});
    Call("setKanban2Sw", {UiValue::Num(sw2)});
}

void MenuController::SetNoticePictNum(int32_t value) {  // 0xDBEB70, ret 4
    if (!movie) return;
    Call("setNoticePictNum", {UiValue::Num(double(value))});
}

void MenuController::SetNewsScrollSpeed(float speed) {  // 0xDBEC90, ret 4: movss + cvtps2pd
    if (!movie) return;
    Call("setNewsScrollSpeed", {UiValue::Num(double(speed))});
}

// 0xDBEDB0, ret 0xC: all three strings required. Native has no movie null check here; we skip instead of crashing.
void MenuController::SetListTitleString(const char* a, const char* b, const char* c) {
    if (!a || !b || !c || !movie) return;
    Call("setListTitleString", {UiValue::Str(a), UiValue::Str(b), UiValue::Str(c)});
}

// SceneModeState. 0x29A81FC reads the variable (movie vtable +0x44) and continues at 0xDC0EAC:
//   read failed                          -> 0xDC0F1A: f6C = 0x6BC
//   ucomisd vs 2000.0; lahf; test ah,0x44; jp  (MSVC "!=": taken when not equal OR unordered) -> same 0x6BC path
//   equal -> 0xDC0F4B: f1F4 = 0; switch (f1E8 - 1) over the 5-entry table at 0xDC1468; above 4 -> f6C = -2
// then every path reaches 0xDC126A: if (f1F0) f38 = arg; and continues at the common setup 0xDC128B.
MenuController::ScenePath MenuController::PollSceneModeState(float arg) {
    ScenePath path;
    UiValue v;
    const bool ok = movie && movie->GetVariable("SceneModeState", v);
    // The native reads the 8-byte payload without a type check; a non-Number is treated as unordered (ASSUMED).
    const double d = v.type == UiValue::Type::Number ? v.n : std::numeric_limits<double>::quiet_NaN();
    if (!ok) {
        f6C = 0x6BC;
        path = ScenePath::ReadFailed;
    } else if (!(d == kSceneSentinel)) {
        f6C = 0x6BC;
        path = ScenePath::NotSentinel;
    } else {
        f1F4 = 0;
        switch (f1E8) {
            case 1:  // 0xDC0F98: Boolean false, then a zero-value close at the protected continuations.
                Call("dispKanbanPict", {UiValue::Bool(false)});
                Call("closeScene", {});
                path = ScenePath::Case1;
                break;
            case 2:
            case 4:  // 0xDC1258 -> 0x28A0111
                f1F1 = 0, f1F3 = 0, f1F4 = 0;
                f38 = 0.0f;  // 0x1139BDC4
                f6C = 0x63B;
                path = ScenePath::Reset;
                break;
            case 3:
            case 5:  // 0xDC118E: lazy global initialization; UI meaning unresolved
                Native("scene case 3/5 (0xDC118E, unresolved)");
                if (sceneCase35) sceneCase35();
                path = ScenePath::LazyGlobal;
                break;
            default:  // 0xDC125D
                f6C = -2;
                path = ScenePath::OutOfRange;
                break;
        }
        // Cases 1 and 3/5 are ASSUMED to rejoin at 0xDC126A like the reset and default paths (not traced).
    }
    if (f1F0) f38 = arg;  // 0xDC126A -> 0x28FD5FA
    return path;
}

// ---------------------------------------------------------------------------------------------- mock-movie test

namespace {

struct MockMovie : UiMovie {
    struct Call {
        std::string method;
        std::vector<UiValue> args;
    };
    std::vector<Call> calls;
    bool hasScene = true;
    UiValue scene = UiValue::Num(2000.0);
    bool Invoke(const char* method, const std::vector<UiValue>& args) override {
        calls.push_back({method, args});
        return true;
    }
    bool GetVariable(const char* path, UiValue& out) override {
        calls.push_back({std::string("get:") + path, {}});
        if (!hasScene) return false;
        out = scene;
        return true;
    }
};

std::string Sig(const std::vector<UiValue>& a) {  // "NSB": type letters
    std::string s;
    for (const UiValue& v : a) {
        switch (v.type) {
            case UiValue::Type::Bool: s += 'B'; break;
            case UiValue::Type::Number: s += 'N'; break;
            case UiValue::Type::String: s += 'S'; break;
            default: s += '?'; break;
        }
    }
    return s;
}

std::string Names(const std::vector<MockMovie::Call>& c) {
    std::string s;
    for (const auto& x : c) s += (s.empty() ? "" : ",") + x.method;
    return s;
}

struct Checker {
    int pass = 0, fail = 0;
    void operator()(bool ok, const char* what, const std::string& detail = {}) {
        if (ok) ++pass; else ++fail;
        std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, ok || detail.empty() ? "" : ": ", ok ? "" : detail.c_str());
    }
};

}  // namespace

int RunUiControllerSelfTest() {
    Checker check;
    const int token = 1;  // any non-null native argument

    {  // setupMenu kind 0: call order, nine typed values, title branch, state and native call order
        MockMovie m;
        MenuController c(&m, 4);
        c.f68 = 77, c.f44 = 5, c.f3C = 9, c.f40 = 9;
        MenuDescriptor d;
        d.kind90 = 0, d.b98 = 1, d.b94 = 1;
        c.SetupMenu(&d);
        check(Names(m.calls) == "setupMenu,setListTitleString", "setupMenu: call order", Names(m.calls));
        const auto& a = m.calls[0].args;
        check(Sig(a) == "NNBBBBBBB", "setupMenu: 9 values N N B B B B B B B", Sig(a));
        check(a[0].n == 0 && a[1].n == 1 && a[2].b && !a[3].b && a[4].b && !a[5].b && !a[6].b && !a[7].b && !a[8].b,
              "setupMenu: values (kind, f1FC, f200=b98, f201=b97, f203=b94, f204=b95, f202=b96, false, false)");
        const auto& t = m.calls[1].args;
        check(Sig(t) == "SSS" && t[0].s == "$TXMLO00016" && t[1].s.empty() && t[2].s.empty(),
              "setupMenu kind 0: setListTitleString($TXMLO00016, \"\", \"\")", t.size() ? t[0].s : "");
        check(c.f3C == 0 && c.f40 == -1 && c.f1FC == 1 && c.f1FD == 1 && c.f1FE == 0 && c.f4C == 77 && c.f50 == 0 &&
                  c.f54 == 0, "setupMenu kind 0: state f3C=0 f40=-1 f1FC f1FD f4C=f68");
        check(c.native.size() == 3 && c.native[0] == "vcall+0x90" && c.native[1] == "vcall+0x8C" &&
                  c.native[2] == "0xDBEF00(5)", "setupMenu: native calls +0x90, +0x8C, 0xDBEF00(this+0x44) after the movie calls");
    }
    {  // kind 1 -> $TXCNA01003
        MockMovie m;
        MenuController c(&m, 0);
        MenuDescriptor d;
        d.kind90 = 1;
        c.SetupMenu(&d);
        check(m.calls.size() == 2 && m.calls[1].args[0].s == "$TXCNA01003" && m.calls[0].args[1].n == 0,
              "setupMenu kind 1: title $TXCNA01003, f1FC 0 with no buttons");
    }
    {  // kind 2 on a fresh controller -> third branch: empty title; f50/f54 from f68
        MockMovie m;
        MenuController c(&m, 2);
        c.f68 = 12;
        MenuDescriptor d;
        d.kind90 = 2;
        c.SetupMenu(&d);
        check(m.calls.size() == 2 && m.calls[1].args[0].s.empty() && !m.calls[1].args[0].nullString,
              "setupMenu kind 2: title \"\" (f1FD clear)", m.calls.size() > 1 ? m.calls[1].args[0].s : "");
        check(c.f1FD == 0 && c.f1FE == 1 && c.f1FF == 1 && c.f4C == 0 && c.f50 == 12 && c.f54 == 12,
              "setupMenu kind 2: f1FE f1FF, f50=f54=f68");
        // f1FD is sticky: a later kind-0 sets it; then kind 3 still takes the key branch with +0x90 != 0.
        d.kind90 = 0;
        c.SetupMenu(&d);
        d.kind90 = 3;
        c.SetupMenu(&d);
        check(m.calls.size() == 6 && m.calls[3].args[0].s == "$TXMLO00016" && m.calls[5].args[0].s == "$TXCNA01003",
              "setupMenu: sticky f1FD (kind 3 after kind 0 -> $TXCNA01003)");
    }
    {  // guards
        MockMovie m;
        MenuController c(&m, 1);
        c.SetupMenu(nullptr);
        c.SetupTitle(nullptr);
        c.SetupStageSelect(nullptr);
        c.SetupTagSelect(nullptr);
        c.SetupDifficultyDlg(nullptr);
        c.SetupLoginBonus(nullptr);
        c.SetupLoginBonusStateOnly(nullptr);
        c.SetupForDescriptor(nullptr);
        MenuController none(nullptr, 1);
        MenuDescriptor d;
        none.SetupMenu(&d);
        none.SetupTitle(&token);
        check(m.calls.empty() && c.f40 == 0 && none.f40 == 0 && none.native.empty(),
              "setup*: null movie or null argument -> no call, no state change");
    }
    {  // setupTitle / setupStageSelect / setupTagSelect / setupDifficultyDlg / setupLoginBonus
        MockMovie m;
        MenuController c(&m, 1);
        c.SetupTitle(&token);
        const bool title = c.f3C == 1 && c.f40 == -1;
        c.f40 = 7;
        c.SetupStageSelect(&token);
        const bool stage = c.f3C == 2 && c.f40 == -1 && c.native.size() == 2 && c.native[0] == "vcall+0x90" &&
                           c.native[1] == "vcall+0x8C";
        c.f40 = 7;
        c.SetupTagSelect(&token);
        const bool tag = c.f3C == 3 && c.f40 == -1 && c.native.size() == 2;
        c.SetupDifficultyDlg(&token);
        const bool difficulty = c.f3C == 4 && c.f40 == -1;
        c.SetupLoginBonus(&token);
        const bool login = c.f3C == 5 && c.f40 == -1;
        bool empty = true;
        for (const auto& x : m.calls) empty = empty && x.args.empty();
        check(Names(m.calls) == "setupTitle,setupStageSelect,setupTagSelect,setupDifficultyDlg,setupLoginBonus" && empty,
              "descriptor setup helpers: five zero-value movie calls in order", Names(m.calls));
        check(title && stage && tag && difficulty && login,
              "descriptor setup states f3C 1..5, f40 -1; stage select then +0x90, +0x8C");
    }
    {  // DBCFC0 descriptor dispatcher and the one D90050 login-bonus override
        MockMovie m;
        MenuController c(&m, 0);
        MenuDescriptor d;
        for (int mode = 1; mode <= 5; ++mode) {
            d.setupKind8C = mode;
            c.SetupForDescriptor(&d);
        }
        check(Names(m.calls) == "setupTitle,setupStageSelect,setupTagSelect,setupDifficultyDlg,setupLoginBonus" &&
                  c.f3C == 5 && c.f40 == -1,
              "descriptor +0x8C modes 1..5 dispatch to Title/Stage/Tag/Difficulty/Login", Names(m.calls));
        m.calls.clear(), c.native.clear();
        c.SetupForDescriptor(&d, true);
        check(m.calls.empty() && c.f3C == 5 && c.f40 == -1,
              "vftable 0x13F27F8: mode 5 uses state-only login-bonus override 0xD90050");
        bool fallback = false;
        d.setupKind8C = 0;
        c.virt20 = [&](const MenuDescriptor* seen) { fallback = seen == &d; };
        c.SetupForDescriptor(&d);
        check(fallback && c.f3C == -1 && c.native.size() == 1 && c.native[0] == "vcall+0x20",
              "descriptor mode outside 1..5: f3C=-1 and virtual +0x20 fallback");
        c.virt20 = {};
        c.SetupForDescriptor(&d);
        check(Names(m.calls) == "setupMenu,setListTitleString" && c.f3C == 0 && c.f40 == -1,
              "concrete descriptor fallback +0x20 defaults to recovered setupMenu", Names(m.calls));
    }
    {  // setBtnInfo
        MockMovie m;
        MenuController c(&m, 3);
        c.SetBtnInfo(1, "A", nullptr, "C", true, true, 0x0F, 24, 5, 0xFFFFFFFFu);
        check(m.calls.size() == 1 && Sig(m.calls[0].args) == "NSSSBBNNNN", "setBtnInfo: 10 values N S S S B B N N N N",
              m.calls.empty() ? "" : Sig(m.calls[0].args));
        const auto& a = m.calls[0].args;
        check(a[0].n == 1 && a[1].s == "A" && a[2].nullString && a[3].s == "C" && a[4].b && a[5].b && a[6].n == 0x17 &&
                  a[7].n == 24 && a[8].n == 5 && a[9].n == 4294967295.0,
              "setBtnInfo: boolA clears bit 3, boolB sets bit 4 (0x0F -> 0x17), last value unsigned");
        const UiButtonRecord& r = c.buttons[1];
        check(r.a == std::optional<std::string>("A") && !r.b && r.c == std::optional<std::string>("C") && r.boolA &&
                  r.boolB && r.flags == 0x17, "setBtnInfo: record cached at +0x250 + i*0x14");
        m.calls.clear();
        c.SetBtnInfo(0, "A", "B", "C", false, true, 0x80, 0, 0, 0);
        c.SetBtnInfo(0, "A", "B", "C", false, true, 0x100, 0, 0, 0);
        check(m.calls.size() == 2 && m.calls[0].args[6].n == 0x88 && m.calls[1].args[6].n == 0x108,
              "setBtnInfo: !boolA sets bit 3; bit 7 or bit 8 clears bit 4");
        m.calls.clear();
        c.SetBtnInfo(-1, "A", "B", "C", 0, 0, 0, 0, 0, 0);
        c.SetBtnInfo(3, "A", "B", "C", 0, 0, 0, 0, 0, 0);
        c.SetBtnInfo(0, nullptr, nullptr, "C", 0, 0, 0, 0, 0, 0);
        c.SetBtnInfo(0, "A", "B", "C", 0, 0, 0, 25, 0, 0);
        c.SetBtnInfo(0, "A", "B", "C", 0, 0, 0, -1, 0, 0);
        c.SetBtnInfo(0, "A", "B", "C", 0, 0, 0, 0, 6, 0);
        check(m.calls.empty(), "setBtnInfo: rejects index out of 0..f48-1, no A/B string, value 25/-1, value 6");
        c.SetBtnString(1, nullptr, "b2", "c2");
        check(m.calls.size() == 1 && Sig(m.calls[0].args) == "NSSS" && m.calls[0].args[0].n == 1 && !c.buttons[1].a &&
                  c.buttons[1].b == std::optional<std::string>("b2") && c.buttons[1].flags == 0x17 && c.buttons[1].boolA,
              "setBtnString: N S S S; updates the cached strings only");
        m.calls.clear();
        c.SetBtnString(1, nullptr, nullptr, "c");
        c.SetBtnString(5, "a", "b", "c");
        check(m.calls.empty(), "setBtnString: same index and A/B string guards");
        for (int icon : {-1, 0, 8, 9}) c.SetBtnIcon(2, icon);
        c.SetBtnIcon(3, 1);
        check(m.calls.size() == 2 && Sig(m.calls[0].args) == "NN" && m.calls[0].args[1].n == 0 &&
                  m.calls[1].args[1].n == 8, "setBtnIcon: N N; icons 0..8 accepted (8 included), -1/9 and bad index rejected");
    }
    {  // setListInfo order and guard
        MockMovie m;
        MenuController c(&m, 0);
        c.SetListInfo(29, 2, 3, "four", 5, "six", 7, 8);
        c.SetListInfo(30, 2, 3, "four", 5, "six", 7, 8);
        c.SetListInfo(-1, 2, 3, "four", 5, "six", 7, 8);
        const bool one = m.calls.size() == 1;
        const auto& a = m.calls[0].args;
        check(one && Sig(a) == "NNNNNSNSN" && a[0].n == 29 && a[1].n == 29 && a[2].n == 2 && a[3].n == 3 && a[4].n == 7 &&
                  a[5].s == "four" && a[6].n == 5 && a[7].s == "six" && a[8].n == 8,
              "setListInfo: (a1, a1, a2, a3, a7, s4, a5, s6, a8); a1 0..29", one ? Sig(a) : "");
    }
    {  // help / notice / news / list title
        MockMovie m;
        MenuController c(&m, 0);
        c.SetKeyHelpString(nullptr);
        c.SetHelpString(nullptr);
        c.SetNoticeString(nullptr, 3);
        c.SetListTitleString("a", nullptr, "c");
        const bool rejected = m.calls.empty() && c.native.empty();
        c.SetKeyHelpString("$KEY");
        c.SetHelpString("$HELP");
        c.SetNoticeString("$NOTE", 3);
        c.SetNoticePictNum(4);
        c.SetNewsScrollSpeed(0.1f);
        c.SetListTitleString("a", "b", "c");
        check(rejected, "help/notice/list title: null strings rejected");
        check(Names(m.calls) == "setKeyHelpString,setHelpString,setNoticeString,setKanbanSw,setKanban2Sw,setNoticePictNum,setNewsScrollSpeed,setListTitleString",
              "help/notice/news/title: call order", Names(m.calls));
        check(Sig(m.calls[0].args) == "S" && Sig(m.calls[1].args) == "S" && Sig(m.calls[2].args) == "SN" &&
                  m.calls[2].args[1].n == 3 && m.calls[3].args[0].n == 0 && m.calls[4].args[0].n == 0 &&
                  Sig(m.calls[5].args) == "N" && m.calls[5].args[0].n == 4 &&
                  Sig(m.calls[6].args) == "N" && m.calls[6].args[0].n == double(0.1f) && Sig(m.calls[7].args) == "SSS",
              "help/notice/news/title: value types; scroll speed is float widened to double");
        check(c.native.size() == 1 && c.native[0] == "0xDBE5B0(3)",
              "setNoticeString: invokes exact 0xDBE5B0 helper after the notice call");
        m.calls.clear();
        for (int value : {0, 1, 2}) c.SetNoticeString("n", value);
        check(Names(m.calls) == "setNoticeString,setKanbanSw,setKanban2Sw,setNoticeString,setKanbanSw,setKanban2Sw,"
                                "setNoticeString,setKanbanSw,setKanban2Sw" &&
                  m.calls[1].args[0].n == 1 && m.calls[2].args[0].n == 0 &&
                  m.calls[4].args[0].n == 1 && m.calls[5].args[0].n == 1 &&
                  m.calls[7].args[0].n == 0 && m.calls[8].args[0].n == 0,
              "0xDBE5B0: modes 0/1/other -> Kanban switches (1,0)/(1,1)/(0,0)");
    }
    {  // SceneModeState
        auto run = [](bool has, UiValue value, int e8, uint8_t f0, MenuController::ScenePath& path) {
            static MockMovie m;
            m = MockMovie{};
            m.hasScene = has, m.scene = value;
            MenuController c(&m, 0);
            c.f1E8 = e8, c.f1F0 = f0, c.f1F1 = 1, c.f1F3 = 1, c.f1F4 = 1, c.f38 = 9.0f, c.f6C = 1;
            path = c.PollSceneModeState(0.5f);
            return c;
        };
        using P = MenuController::ScenePath;
        P p;
        MenuController c = run(false, {}, 2, 0, p);
        check(p == P::ReadFailed && c.f6C == 0x6BC && c.f1F4 == 1 && c.f38 == 9.0f, "SceneModeState: read failure -> f6C 0x6BC");
        c = run(true, UiValue::Num(1999.0), 2, 0, p);
        check(p == P::NotSentinel && c.f6C == 0x6BC && c.f1F4 == 1, "SceneModeState: 1999 (not the 2000.0 sentinel) -> f6C 0x6BC");
        c = run(true, UiValue::Num(std::numeric_limits<double>::quiet_NaN()), 2, 0, p);
        check(p == P::NotSentinel && c.f6C == 0x6BC, "SceneModeState: NaN (unordered) -> f6C 0x6BC");
        c = run(true, UiValue::Num(2000.0), 2, 0, p);
        check(p == P::Reset && c.f1F1 == 0 && c.f1F3 == 0 && c.f1F4 == 0 && c.f38 == 0.0f && c.f6C == 0x63B,
              "SceneModeState 2000.0, case 2: reset f1F1 f1F3 f1F4, f38 0.0, f6C 0x63B");
        c = run(true, UiValue::Num(2000.0), 4, 1, p);
        check(p == P::Reset && c.f38 == 0.5f && c.f6C == 0x63B, "SceneModeState case 4 with f1F0: reset, then f38 = argument");
        bool hook = false;
        c = run(true, UiValue::Num(2000.0), 1, 0, p);
        check(p == P::Case1 && c.f1F4 == 0 && c.f1F1 == 1 && c.f6C == 1 && c.native.empty(),
              "SceneModeState case 1: f1F4 cleared; native state otherwise retained");
        // Run once with a visible mock to verify the protected movie-call continuations exactly.
        MockMovie case1Movie;
        case1Movie.hasScene = true, case1Movie.scene = UiValue::Num(2000.0);
        MenuController case1(&case1Movie, 0);
        case1.f1E8 = 1;
        check(case1.PollSceneModeState(0) == P::Case1 &&
                  Names(case1Movie.calls) == "get:SceneModeState,dispKanbanPict,closeScene" &&
                  Sig(case1Movie.calls[1].args) == "B" && !case1Movie.calls[1].args[0].b && case1Movie.calls[2].args.empty(),
              "SceneModeState case 1: dispKanbanPict(false), then closeScene()", Names(case1Movie.calls));
        for (int e8 : {3, 5}) {
            c = run(true, UiValue::Num(2000.0), e8, 0, p);
            hook = hook || (p != P::LazyGlobal || c.f1F4 != 0 || c.f6C != 1);
        }
        check(!hook, "SceneModeState cases 3 and 5: shared lazy-global path, f1F4 cleared");
        bool range = true;
        for (int e8 : {0, 6, -3}) {
            c = run(true, UiValue::Num(2000.0), e8, 0, p);
            range = range && p == P::OutOfRange && c.f6C == -2 && c.f1F4 == 0;
        }
        check(range, "SceneModeState: f1E8 outside 1..5 -> f6C -2 (unsigned f1E8-1 > 4)");
        c = run(false, {}, 2, 1, p);
        check(c.f38 == 0.5f, "SceneModeState: f1F0 stores the argument on the failure path too");
        c = run(true, UiValue::Str("2000"), 2, 0, p);
        check(p == P::NotSentinel, "SceneModeState: a String value is not the sentinel");
    }
    std::printf("ui-controller: %d/%d checks pass\n", check.pass, check.pass + check.fail);
    return check.fail;
}

}  // namespace hw
