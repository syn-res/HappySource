// Squirrel 2.1.1 script host implementation (declared in script.h).
// squirrel211 is built narrow-char; hwrt's UNICODE defines would make squirrel.h select SQUNICODE (wchar_t).
#undef UNICODE
#undef _UNICODE

#include "script.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <regex>
#include <sstream>

#include <squirrel.h>
#include <sqstdaux.h>
#include <sqstdmath.h>
#include <sqstdstring.h>

#include "bfbr.h"

namespace hw {
namespace {

struct NativeConstant {
    const char* name;
    int value;
};
const NativeConstant kNativeConstants[] = {
#include "script_consts.inc"
};

ScriptVm* Host(HSQUIRRELVM v) { return static_cast<ScriptVm*>(sq_getforeignptr(v)); }

void PrintFunc(HSQUIRRELVM v, const SQChar* fmt, ...) {
    char buf[2048];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, args);
    va_end(args);
    if (ScriptVm* h = Host(v)) h->AddOutput(buf);
}

void CompileError(HSQUIRRELVM v, const SQChar* desc, const SQChar* source, SQInteger line, SQInteger column) {
    std::ostringstream s;
    s << source << ":" << line << ":" << column << ": compile error: " << desc;
    if (ScriptVm* h = Host(v)) h->AddError(s.str());
}

// Runtime error handler: the error value plus the script call stack.
SQInteger RuntimeError(HSQUIRRELVM v) {
    std::ostringstream s;
    const SQChar* msg = "(non-string error)";
    if (sq_gettop(v) >= 2) {
        sq_tostring(v, 2);
        sq_getstring(v, -1, &msg);
    }
    s << "runtime error: " << msg;
    SQStackInfos si;
    for (SQInteger level = 1; SQ_SUCCEEDED(sq_stackinfos(v, level, &si)); ++level)
        s << "\n  at " << (si.funcname ? si.funcname : "?") << " (" << (si.source ? si.source : "?") << ":" << si.line << ")";
    if (ScriptVm* h = Host(v)) h->AddError(s.str());
    return 0;
}

// Generic native trampoline: free variable 0 (pushed after the arguments) is the NativeSlot pointer.
SQInteger CallNative(HSQUIRRELVM v) {
    SQUserPointer p = nullptr;
    const SQInteger top = sq_gettop(v);
    sq_getuserpointer(v, top, &p);
    auto* slot = static_cast<ScriptVm::NativeSlot*>(p);
    std::vector<ScriptValue> args;
    for (SQInteger i = 2; i < top; ++i) {  // 1 = this
        ScriptValue a;
        switch (sq_gettype(v, i)) {
        case OT_NULL:
            break;
        case OT_STRING: {
            const SQChar* s = nullptr;
            sq_getstring(v, i, &s);
            a.type = ScriptValue::Type::String;
            a.s = s;
            break;
        }
        case OT_INTEGER: {
            SQInteger n = 0;
            sq_getinteger(v, i, &n);
            a = ScriptValue::Int(n);
            break;
        }
        case OT_FLOAT: {
            SQFloat f = 0;
            sq_getfloat(v, i, &f);
            a = ScriptValue::Float(f);
            break;
        }
        case OT_BOOL: {
            SQBool b = SQFalse;
            sq_getbool(v, i, &b);
            a = ScriptValue::Bool(b != SQFalse);
            break;
        }
        default:
            return sq_throwerror(v, (slot->name + ": unsupported argument type").c_str());
        }
        args.push_back(std::move(a));
    }
    ScriptValue ret;
    std::string err = slot->fn(args, ret);
    if (!err.empty()) return sq_throwerror(v, (slot->name + ": " + err).c_str());
    switch (ret.type) {
    case ScriptValue::Type::Null: return 0;
    case ScriptValue::Type::Bool: sq_pushbool(v, ret.i ? SQTrue : SQFalse); break;
    case ScriptValue::Type::Int: sq_pushinteger(v, SQInteger(ret.i)); break;
    case ScriptValue::Type::Float: sq_pushfloat(v, SQFloat(ret.f)); break;
    case ScriptValue::Type::String: sq_pushstring(v, ret.s.c_str(), -1); break;
    }
    return 1;
}

std::string Text(const Bytes& b) { return std::string(b.begin(), b.end()); }

bool Cp932Lead(unsigned char c) { return (c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC); }

// The scripts are CP932. A double-byte character's trail byte can be 0x5C ('\', e.g. 表 = 95 5C), which the stock
// 2.1.1 lexer reads as an escape inside "..." / '...' literals. The original compiler accepted these (its own
// tutorial contains them), so it must have been DBCS-aware. Doubling such a trail byte inside an escaping
// literal makes the stock lexer produce exactly the original bytes; code, comments and @"verbatim" strings are
// copied unchanged.
std::string EscapeCp932TrailBackslashes(const std::string& src) {
    enum class S { Code, Str, Verbatim, Line, Block } s = S::Code;
    char quote = 0;
    std::string out;
    out.reserve(src.size() + 16);
    for (size_t i = 0; i < src.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        const char next = i + 1 < src.size() ? src[i + 1] : '\0';
        switch (s) {
        case S::Code:
            if (c == '/' && next == '/') s = S::Line;
            else if (c == '/' && next == '*') s = S::Block;
            else if (c == '@' && next == '"') {
                out += src[i++];
                s = S::Verbatim;
            } else if (c == '"' || c == '\'') {
                s = S::Str;
                quote = char(c);
            }
            if (Cp932Lead(c) && i + 1 < src.size()) {  // keep DBCS pairs together outside literals too
                out += src[i];
                out += src[++i];
                continue;
            }
            break;
        case S::Str:
            if (Cp932Lead(c) && i + 1 < src.size()) {
                out += src[i];
                out += src[++i];
                if (src[i] == '\\') out += '\\';
                continue;
            }
            if (c == '\\' && i + 1 < src.size()) {  // ordinary escape: copy both
                out += src[i];
                out += src[++i];
                continue;
            }
            if (c == quote) s = S::Code;
            break;
        case S::Verbatim:
            if (Cp932Lead(c) && i + 1 < src.size()) {
                out += src[i];
                out += src[++i];
                continue;
            }
            if (c == '"') {
                if (next == '"') out += src[i++];  // "" inside a verbatim string
                else s = S::Code;
            }
            break;
        case S::Line:
            if (c == '\n') s = S::Code;
            break;
        case S::Block:
            if (c == '*' && next == '/') {
                out += src[i++];
                s = S::Code;
            }
            break;
        }
        out += src[i];
    }
    return out;
}

// Argument checks for natives: "is" = types in order (i int, n number, s string, b bool-or-int).
bool Args(const std::vector<ScriptValue>& a, const char* types) {
    size_t n = std::char_traits<char>::length(types);
    if (a.size() != n) return false;
    for (size_t k = 0; k < n; ++k) {
        auto t = a[k].type;
        bool ok = types[k] == 'i'   ? t == ScriptValue::Type::Int
                  : types[k] == 'n' ? (t == ScriptValue::Type::Int || t == ScriptValue::Type::Float)
                  : types[k] == 's' ? t == ScriptValue::Type::String
                  : types[k] == 'b' ? (t == ScriptValue::Type::Bool || t == ScriptValue::Type::Int)
                                    : false;
        if (!ok) return false;
    }
    return true;
}

}  // namespace

struct ScriptVm::ThreadRef {
    HSQOBJECT obj;
    SQVM* vm = nullptr;
};

ScriptVm::ScriptVm() {
    v_ = sq_open(1024);
    sq_setforeignptr(v_, this);
    sq_setprintfunc(v_, PrintFunc);
    sq_setcompilererrorhandler(v_, CompileError);
    sq_newclosure(v_, RuntimeError, 0);
    sq_seterrorhandler(v_);
    sq_pushroottable(v_);
    sqstd_register_mathlib(v_);
    sqstd_register_stringlib(v_);
    sq_pop(v_, 1);
}

ScriptVm::~ScriptVm() {
    for (auto& t : threads_) sq_release(v_, &t->obj);
    sq_close(v_);
}

void ScriptVm::Register(const std::string& name, Native fn) {
    natives_.push_back(std::make_unique<NativeSlot>(NativeSlot{name, std::move(fn)}));
    sq_pushroottable(v_);
    sq_pushstring(v_, name.c_str(), -1);
    sq_pushuserpointer(v_, natives_.back().get());
    sq_newclosure(v_, CallNative, 1);
    sq_setnativeclosurename(v_, -1, name.c_str());
    sq_newslot(v_, -3, SQFalse);
    sq_pop(v_, 1);
}

bool ScriptVm::Compile(const std::string& source, const std::string& sourceName) {
    const SQInteger top = sq_gettop(v_);
    const std::string text = EscapeCp932TrailBackslashes(source);
    bool ok = SQ_SUCCEEDED(sq_compilebuffer(v_, text.data(), SQInteger(text.size()), sourceName.c_str(), SQTrue));
    sq_settop(v_, top);
    return ok;
}

bool ScriptVm::Run(const std::string& source, const std::string& sourceName) {
    const SQInteger top = sq_gettop(v_);
    const std::string text = EscapeCp932TrailBackslashes(source);
    bool ok = SQ_SUCCEEDED(sq_compilebuffer(v_, text.data(), SQInteger(text.size()), sourceName.c_str(), SQTrue));
    if (ok) {
        sq_pushroottable(v_);
        ok = SQ_SUCCEEDED(sq_call(v_, 1, SQFalse, SQTrue));
    }
    sq_settop(v_, top);
    return ok;
}

std::vector<std::string> ScriptVm::DefineLiteralConstants(const std::string& source, const std::string& sourceName) {
    static const std::regex line(
        R"(^[ \t]*([A-Za-z_]\w*)[ \t]*<-[ \t]*(-?(?:0x[0-9A-Fa-f]+|\d+(?:\.\d+)?)|true|false|"[^"\\\r\n]*")[ \t]*;?[ \t]*(?://[^\r\n]*)?\r?$)",
        std::regex::multiline);
    std::vector<std::string> names;
    for (std::sregex_iterator it(source.begin(), source.end(), line), last; it != last; ++it) {
        std::string stmt = (*it)[1].str() + " <- " + (*it)[2].str() + ";";
        if (Run(stmt, sourceName)) names.push_back((*it)[1]);
    }
    return names;
}

void ScriptVm::DefineGameConstants(const std::filesystem::path& dataDir) {
    sq_pushroottable(v_);
    for (const auto& c : kNativeConstants) {
        sq_pushstring(v_, c.name, -1);
        sq_pushinteger(v_, c.value);
        sq_newslot(v_, -3, SQFalse);
    }
    sq_pop(v_, 1);
    std::filesystem::path p = dataDir / "nut" / "sq_startup.nut";
    if (!std::filesystem::exists(p)) {
        AddError("missing " + p.string());
        return;
    }
    DefineLiteralConstants(Text(ReadResource(p)), "nut\\sq_startup.nut");
}

bool ScriptVm::HasRoot(const std::string& name) {
    const SQInteger top = sq_gettop(v_);
    sq_pushroottable(v_);
    sq_pushstring(v_, name.c_str(), -1);
    bool ok = SQ_SUCCEEDED(sq_rawget(v_, -2));
    sq_settop(v_, top);
    return ok;
}

bool ScriptVm::CallWithSeed(const std::string& function, const std::map<std::string, int>& seed) {
    const SQInteger top = sq_gettop(v_);
    sq_pushroottable(v_);
    sq_pushstring(v_, function.c_str(), -1);
    if (SQ_FAILED(sq_rawget(v_, -2)) || sq_gettype(v_, -1) != OT_CLOSURE) {
        sq_settop(v_, top);
        return false;
    }
    sq_pushroottable(v_);  // this
    sq_newtable(v_);
    for (const auto& [k, val] : seed) {
        sq_pushstring(v_, k.c_str(), -1);
        sq_pushinteger(v_, val);
        sq_newslot(v_, -3, SQFalse);
    }
    bool ok = SQ_SUCCEEDED(sq_call(v_, 2, SQFalse, SQTrue));
    sq_settop(v_, top);
    return ok;
}

bool ScriptVm::Call(const std::string& function) {
    const SQInteger top = sq_gettop(v_);
    sq_pushroottable(v_);
    sq_pushstring(v_, function.c_str(), -1);
    if (SQ_FAILED(sq_rawget(v_, -2)) || sq_gettype(v_, -1) != OT_CLOSURE) {
        sq_settop(v_, top);
        AddError("function '" + function + "' does not exist");
        return false;
    }
    sq_pushroottable(v_);
    bool ok = SQ_SUCCEEDED(sq_call(v_, 1, SQFalse, SQTrue));
    sq_settop(v_, top);
    return ok;
}

bool ScriptVm::StartThread(const std::string& function) {
    const SQInteger top = sq_gettop(v_);
    auto t = std::make_unique<ThreadRef>();
    t->vm = sq_newthread(v_, 1024);
    sq_setforeignptr(t->vm, this);  // per-VM: without it, print output and coroutine errors would be dropped
    sq_resetobject(&t->obj);
    sq_getstackobj(v_, -1, &t->obj);
    sq_addref(v_, &t->obj);
    sq_settop(v_, top);
    SQVM* th = t->vm;
    sq_pushroottable(th);
    sq_pushstring(th, function.c_str(), -1);
    if (SQ_FAILED(sq_rawget(th, -2)) || sq_gettype(th, -1) != OT_CLOSURE) {
        AddError("function '" + function + "' does not exist");
        sq_release(v_, &t->obj);
        return false;
    }
    sq_pushroottable(th);
    threads_.push_back(std::move(t));
    const void* saved = current_;
    current_ = th;
    const bool ok = SQ_SUCCEEDED(sq_call(th, 1, SQFalse, SQTrue));
    current_ = saved;
    if (sq_getvmstate(th) != SQ_VMSTATE_SUSPENDED) sq_settop(th, 0);
    return ok;
}

bool ScriptVm::Resume() {
    bool ok = true;
    const size_t n = threads_.size();  // threads started while resuming wait for the next pass
    for (size_t i = 0; i < n && i < threads_.size(); ++i) {
        SQVM* th = threads_[i]->vm;
        if (sq_getvmstate(th) != SQ_VMSTATE_SUSPENDED) continue;
        current_ = th;
        ok = SQ_SUCCEEDED(sq_wakeupvm(th, SQFalse, SQFalse, SQTrue)) && ok;
        current_ = nullptr;
        if (sq_getvmstate(th) != SQ_VMSTATE_SUSPENDED) sq_settop(th, 0);
    }
    for (size_t i = 0; i < threads_.size();) {  // finished threads released
        if (sq_getvmstate(threads_[i]->vm) == SQ_VMSTATE_SUSPENDED) {
            ++i;
            continue;
        }
        sq_release(v_, &threads_[i]->obj);
        threads_.erase(threads_.begin() + std::ptrdiff_t(i));
    }
    return ok;
}

bool ScriptVm::Running() const {
    for (const auto& t : threads_)
        if (sq_getvmstate(t->vm) == SQ_VMSTATE_SUSPENDED) return true;
    return false;
}

std::vector<std::string> ScriptVm::RootStringArray(const std::string& name) {
    std::vector<std::string> out;
    const SQInteger top = sq_gettop(v_);
    sq_pushroottable(v_);
    sq_pushstring(v_, name.c_str(), -1);
    if (SQ_SUCCEEDED(sq_rawget(v_, -2)) && sq_gettype(v_, -1) == OT_ARRAY) {
        sq_pushnull(v_);
        while (SQ_SUCCEEDED(sq_next(v_, -2))) {
            const SQChar* s = nullptr;
            if (sq_gettype(v_, -1) == OT_STRING && SQ_SUCCEEDED(sq_getstring(v_, -1, &s))) out.emplace_back(s);
            sq_pop(v_, 2);
        }
    }
    sq_settop(v_, top);
    return out;
}

namespace {

// Natives called by stage_setting.nut (GimmickDisable / GimmickSetting).
void RegisterStageNatives(ScriptVm& vm, StageSetting& out) {
    vm.Register("SetGimmickColor", [&](const auto& a, auto&) -> std::string {
        if (!Args(a, "si")) return "expects (tag, color)";
        out.colours[a[0].s] = int(a[1].i);
        return {};
    });
    vm.Register("SetGimmickBuild", [&](const auto& a, auto&) -> std::string {
        if (!Args(a, "si")) return "expects (tag, state)";
        out.builds[a[0].s] = int(a[1].i);
        return {};
    });
    vm.Register("SetGimmickDisable", [&](const auto& a, auto&) -> std::string {
        if (!Args(a, "s")) return "expects (tag)";
        out.disabled.push_back(a[0].s);
        return {};
    });
}

void PrintStageSetting(const StageSetting& st) {
    for (const auto& [tag, c] : st.colours) std::printf("color %s %d\n", tag.c_str(), c);
    for (const auto& [tag, b] : st.builds) std::printf("build %s %d\n", tag.c_str(), b);
    for (const auto& tag : st.disabled) std::printf("disable %s\n", tag.c_str());
    for (const auto& f : st.gimmickFiles) std::printf("file %s\n", f.c_str());
}

}  // namespace

StageSetting RunStageSetting(const Bres& stage, const std::filesystem::path& dataDir, int settingId) {
    StageSetting out;
    const BresEntry* nut = stage.Find("stage_setting.nut");
    if (!nut) return out;
    ScriptVm vm;
    vm.DefineGameConstants(dataDir);
    RegisterStageNatives(vm, out);
    const std::string name = stage.assetName + "#stage_setting.nut";
    if (vm.Run(Text(nut->data), name)) {
        out.ran = true;
        const std::map<std::string, int> seed{{"settingID_", settingId}};
        vm.CallWithSeed("GimmickDisable", seed);
        vm.CallWithSeed("GimmickSetting", seed);
        for (auto f : vm.RootStringArray("gStageGimmickFileList")) {
            if (f.size() > 5 && Lower(f.substr(f.size() - 5)) == ".bres") f.resize(f.size() - 5);
            out.gimmickFiles.push_back(f);
        }
    }
    out.errors = vm.Errors();
    for (const auto& e : out.errors) std::fprintf(stderr, "script: %s\n", e.c_str());
    return out;
}

// ---- Campaign missions ----

// scr_* natives the game implements (MissionScript::Host::Call); the rest of the tutorial set is above.
const char* const kHostNatives[] = {
    "scr_BotPlayerDisableInterruptActionMode",
    "scr_BotPlayerDisableLearningSkillByLevelUp",
    "scr_BotPlayerEnableInterruptActionMode",
    "scr_BotPlayerGetEnchant",
    "scr_BotPlayerGetLife",
    "scr_BotPlayerGetLifeRate",
    "scr_BotPlayerLearnSkill",
    "scr_BotPlayerRegistAndCreate",
    "scr_BotPlayerSetActionTrigger",
    "scr_BotPlayerSetLifeRate",
    "scr_BotPlayerSetLifeRecover",
    "scr_BotPlayerSetMapIconVisible",
    "scr_BotPlayerSetRespawnEnable",
    "scr_BotPlayerSetSyncBreakCastleMonumentWithPlayer",
    "scr_BotPlayerSetVoiceReactionNextHeal",
    "scr_BotPlayerSpawnToMonument",
    "scr_BotPlayerSpawnToWorld",
    "scr_CloseKeyHelp",
    "scr_CloseMissionExpainText",
    "scr_CompleteMonumentBuild",
    "scr_CreateSceneEffect",
    "scr_CreateSceneSound",
    "scr_DisableGameReward",
    "scr_FadeIn",
    "scr_FadeOutBlack",
    "scr_ForceReleaseGameCountDownTimer",
    "scr_ForceStopGameCountDownTimer",
    "scr_GetGameCameraAngleType",
    "scr_GetGimmickBuildState",
    "scr_GetMonumentPowerColor",
    "scr_GetOpenVoiceMacroWindowType",
    "scr_GetRecordTotalHealCount",
    "scr_GimmickWakeUpEnable",
    "scr_HUDOpenGameBattleStart",
    "scr_IsConnectingGamePad",
    "scr_IsControlModeBeginner",
    "scr_IsFadeFinish",
    "scr_IsOpenDialog",
    "scr_OpenDialog",
    "scr_OpenKeyHelp",
    "scr_OpenMissionExpainText",
    "scr_PauseOff",
    "scr_PauseOn",
    "scr_PlayStageBgm",
    "scr_PlayerAddExperience",
    "scr_PlayerDisableLearningSkillByLevelUp",
    "scr_PlayerGetAPRate",
    "scr_PlayerGetJobType",
    "scr_PlayerGetLastVoiceMacroId",
    "scr_PlayerGetLife",
    "scr_PlayerGetLifeRate",
    "scr_PlayerIsCreateBody",
    "scr_PlayerLearnSkill",
    "scr_PlayerSetAPRate",
    "scr_PlayerSetCurrentSkill",
    "scr_PlayerSetEnableGetExperience",
    "scr_PlayerSetFixedProfile",
    "scr_PlayerSetForceRespawnPosition",
    "scr_PlayerSetLife",
    "scr_PlayerSetLifeRate",
    "scr_PlayerWarp",
    "scr_RegistTrapBox",
    "scr_RegistTrapSphere",
    "scr_RemoveScene",
    "scr_RemoveTrap",
    "scr_ResetGameCameraBehind",
    "scr_ResetGameCameraDirection",
    "scr_SetDisableGameBattleStart",
    "scr_SetDisableGimmickType",
    "scr_SetDisableTacticalInfomation",
    "scr_SetEnableGameWinDemo",
    "scr_SetEnableInputPlayerVoiceReaction",
    "scr_SetEnablePlayerHeroPopup",
    "scr_SetEnableSkillPanelAnimation",
    "scr_SetEnableTacticalBannerText",
    "scr_SetEnableTacticalMessageLog",
    "scr_SetEnableVoiceMacroWindowOpenWaitMode",
    "scr_SetGameCameraAngleType",
    "scr_SetInputDisable",
    "scr_SetInputEnable",
    "scr_SetInterruptStageBgm",
    "scr_SetSleepGimmickType",
};

MissionScript::MissionScript(Host& host, const std::filesystem::path& dataDir) : host_(host) {
    vm_.DefineGameConstants(dataDir);
    for (const auto& c : kNativeConstants) constants_[c.name] = c.value;
    auto state = [this](const auto& a, ScriptValue& ret) -> std::string {
        if (!a.empty()) return "expects ()";
        ret = ScriptValue::Int(host_.GameState());
        return {};
    };
    vm_.Register("scr_GetGamePlayingStatus", state);
    vm_.Register("GetGamePlayingStatus", state);
    vm_.Register("scr_SetRebirthTime", [this](const auto& a, auto&) -> std::string {
        if (!Args(a, "iin")) return "expects (target, type, seconds)";
        host_.SetRebirthTime(int(a[0].i), int(a[1].i), float(a[2].Number()));
        return {};
    });
    vm_.Register("scr_WaitStart", [this](const auto& a, auto&) -> std::string {
        if (!Args(a, "n")) return "expects (seconds)";
        wait_ = float(a[0].Number());
        waits_[vm_.CurrentThread()] = wait_;
        return {};
    });
    vm_.Register("scr_Waiting", [this](const auto& a, ScriptValue& ret) -> std::string {
        if (!a.empty()) return "expects ()";
        const auto w = waits_.find(vm_.CurrentThread());
        ret = ScriptValue::Bool(w != waits_.end() ? w->second > 0 : wait_ > 0);
        return {};
    });
    vm_.Register("scr_SetMessageCallback", [this](const auto& a, auto&) -> std::string {
        if (!Args(a, "siii")) return "expects (function, id, cbType, message)";
        if (a[2].i != Constant("CB_TYPE_ONCE") && a[2].i != Constant("CB_TYPE_ALWAYS"))
            return "callback type " + std::to_string(a[2].i) + " not implemented";
        callbacks_.push_back({a[0].s, a[1].i, int(a[2].i), int(a[3].i), {}, 0, {}, 0});
        return {};
    });
    vm_.Register("scr_RemoveCallbackAll", [this](const auto& a, auto&) -> std::string {
        if (!a.empty()) return "expects ()";
        callbacks_.clear();
        return {};
    });
    vm_.Register("scr_RemoveCallbackFromId", [this](const auto& a, auto&) -> std::string {
        if (!Args(a, "i")) return "expects (id)";
        std::erase_if(callbacks_, [&](const Callback& c) { return c.id == a[0].i; });
        return {};
    });
    // Event callbacks: (function, id, cbType, param[, mode]).
    auto eventCb = [this](const char* kind, bool tagParam) {
        return [this, kind, tagParam](const std::vector<ScriptValue>& a, ScriptValue&) -> std::string {
            if (a.size() < 4 || a[0].type != ScriptValue::Type::String) return "expects (function, id, cbType, param)";
            Callback c{a[0].s, a[1].i, int(a[2].i), -1, kind, 0, {}, 0};
            if (tagParam) c.tag = a[3].s;
            else c.param = a[3].type == ScriptValue::Type::Float ? (long long)(a[3].Number() * 1000) : a[3].i;
            if (std::string(kind) == "timer") c.time = float(a[3].Number()), c.param = (long long)(a[3].Number() * 1000);
            callbacks_.push_back(c);
            return {};
        };
    };
    vm_.Register("scr_SetTrapInCallback", eventCb("trapin", false));
    vm_.Register("scr_SetTrapOutCallback", eventCb("trapout", false));
    vm_.Register("scr_SetTimerCallback", eventCb("timer", false));
    vm_.Register("scr_SetBreakCastleGateCallback", eventCb("gate", false));
    vm_.Register("scr_SetBreakMonumentCallback", eventCb("breakmonu", true));
    vm_.Register("scr_SetBuildMonumentCallback", eventCb("buildmonu", true));
    vm_.Register("scr_SetPlayerBeginEnchantCallback", eventCb("enchant", false));
    vm_.Register("scr_SetPlayerCurrentSkillCallback", eventCb("curskill", false));
    vm_.Register("scr_SetPlayerUseSkillCallback", eventCb("useskill", false));
    // (function, id, degrees): fires when the camera has turned that far
    vm_.Register("scr_SetCameraRotationCallback", [this](const std::vector<ScriptValue>& a, ScriptValue&) -> std::string {
        if (a.size() < 3) return "expects (function, id, degrees)";
        callbacks_.push_back({a[0].s, a[1].i, Constant("CB_TYPE_ONCE"), -1, "camrot", (long long)(a[2].Number() * 1000), {}, 0});
        ScriptValue r;
        std::string e;
        host_.Call("camrot.register", {a[2]}, r, e);  // the host starts measuring the camera's turn
        return {};
    });
    // (function, botId, timing / target): the bot's standby / defeat events
    for (const char* kind : {"standby", "target"}) {
        const std::string add = std::string("scr_Add") + (kind[0] == 's' ? "Standby" : "Target") + "EnemyCallback";
        const std::string remove = std::string("scr_Remove") + (kind[0] == 's' ? "Standby" : "Target") + "EnemyCallback";
        vm_.Register(add, [this, kind](const std::vector<ScriptValue>& a, ScriptValue&) -> std::string {
            if (a.size() < 2) return "expects (function, botId, ...)";
            // persistent until scr_Remove*EnemyCallback (the tutorial registers once, removes explicitly)
            callbacks_.push_back({a[0].s, a[1].i, Constant("CB_TYPE_ALWAYS"), -1, kind, a[1].i, {}, 0});
            return {};
        });
        vm_.Register(remove, [this, kind](const std::vector<ScriptValue>& a, ScriptValue&) -> std::string {
            if (a.size() < 1) return "expects (botId)";
            std::erase_if(callbacks_, [&](const Callback& c) { return c.kind == kind && c.param == a[0].i; });
            return {};
        });
    }
    // Everything else the tutorial / campaign scripts call: forwarded to the game (Host::Call).
    for (const char* name : kHostNatives)
        vm_.Register(name, [this, name](const std::vector<ScriptValue>& a, ScriptValue& ret) -> std::string {
            std::string error;
            if (!host_.Call(name, a, ret, error)) return std::string(name) + " is not supported by the host";
            return error;
        });
    for (const char* r : {"clear", "failure", "success"}) {
        std::string name = std::string("scr_GameSetMission") + char(std::toupper(r[0])) + (r + 1);
        vm_.Register(name, [this, r](const auto& a, auto&) -> std::string {
            if (!a.empty()) return "expects ()";
            host_.MissionResult(r);
            return {};
        });
    }
    vm_.Register("scr_CloseMissionConditionText", [this](const auto& a, auto&) -> std::string {
        if (!Args(a, "i")) return "expects (index)";
        host_.CloseMissionConditionText(int(a[0].i));
        return {};
    });
    vm_.Register("scr_PlayerGetPowerColor", [this](const auto& a, ScriptValue& ret) -> std::string {
        if (!a.empty()) return "expects ()";
        int c = 0;
        if (!host_.PlayerPowerColor(c)) return "not supported by host";
        ret = ScriptValue::Int(c);
        return {};
    });
    vm_.Register("scr_GetTeamTotalkillCount", [this](const auto& a, ScriptValue& ret) -> std::string {
        if (!Args(a, "i")) return "expects (color)";
        int kills = 0;
        if (!host_.TeamTotalKillCount(int(a[0].i), kills)) return "not supported by host";
        ret = ScriptValue::Int(kills);
        return {};
    });
    vm_.Register("scr_BotPlayerSetMarchCastleMonument", [this](const auto& a, auto&) -> std::string {
        if (!Args(a, "ib")) return "expects (team, enable)";
        return host_.BotSetMarchCastleMonument(int(a[0].i), a[1].i != 0) ? "" : "not supported by host";
    });
    vm_.Register("scr_BotPlayerSetEnableDamageCastleMonument", [this](const auto& a, auto&) -> std::string {
        if (!Args(a, "ib")) return "expects (team, enable)";
        return host_.BotSetEnableDamageCastleMonument(int(a[0].i), a[1].i != 0) ? "" : "not supported by host";
    });
}

MissionScript::~MissionScript() = default;

int MissionScript::Constant(const std::string& name) const {
    auto it = constants_.find(name);
    return it == constants_.end() ? -1 : it->second;
}

bool MissionScript::Load(const std::string& source, const std::string& sourceName) {
    return vm_.Run(source, sourceName) && vm_.Call("loadMission");
}

bool MissionScript::Start() { return vm_.StartThread("startMission"); }

void MissionScript::Update(float dt) {
    wait_ = std::max(0.0f, wait_ - dt);
    for (auto& [t, w] : waits_) w = std::max(0.0f, w - dt);
    // Timer callbacks (scr_SetTimerCallback): fire when their time runs out (ONCE removed, ALWAYS restarted).
    for (auto& c : callbacks_)
        if (c.kind == "timer" && c.time > 0 && (c.time -= dt) <= 0) {
            pendingStarts_.push_back(c.function);
            if (c.type != Constant("CB_TYPE_ONCE")) c.time = float(c.param) / 1000.0f;
        }
    std::erase_if(callbacks_, [&](const Callback& c) { return c.kind == "timer" && c.time <= 0 && c.type == Constant("CB_TYPE_ONCE"); });
    if (vm_.Running()) vm_.Resume();
    auto starts = std::move(pendingStarts_);
    pendingStarts_.clear();
    for (const auto& f : starts) vm_.StartThread(f);
}

void MissionScript::Fire(const std::string& kind, long long param, const std::string& tag) {
    for (const auto& c : callbacks_)
        if (c.kind == kind && c.param == param && c.tag == tag) pendingStarts_.push_back(c.function);
    std::erase_if(callbacks_, [&](const Callback& c) {
        return c.kind == kind && c.param == param && c.tag == tag && c.type == Constant("CB_TYPE_ONCE");
    });
}

bool MissionScript::HasCallback(const std::string& kind, long long param) const {
    for (const auto& c : callbacks_)
        if (c.kind == kind && c.param == param) return true;
    return false;
}

void MissionScript::Post(int message) {
    // Callbacks run as script threads (they may suspend: mis_Wait, dialogs), started on the next Update.
    for (const auto& c : callbacks_)
        if (c.kind.empty() && c.message == message) pendingStarts_.push_back(c.function);
    std::erase_if(callbacks_, [&](const Callback& c) {
        return c.kind.empty() && c.message == message && c.type == Constant("CB_TYPE_ONCE");
    });
}

std::string LoadMissionSource(const std::filesystem::path& campaignBres, const std::string& entry) {
    Bres b = LoadBres(campaignBres);
    const BresEntry* e = b.Find(entry);
    if (!e) throw std::runtime_error(campaignBres.string() + ": no " + entry);
    return Text(e->data);
}

int RunStageSettingCommand(const std::filesystem::path& bres, const std::filesystem::path& dataDir, int settingId) {
    StageSetting st = RunStageSetting(LoadBres(bres), dataDir, settingId);
    std::printf("stage_setting: ran=%d setting=%d colours=%zu builds=%zu disabled=%zu files=%zu errors=%zu\n",
                st.ran ? 1 : 0, settingId, st.colours.size(), st.builds.size(), st.disabled.size(),
                st.gimmickFiles.size(), st.errors.size());
    PrintStageSetting(st);
    return st.ran && st.errors.empty() ? 0 : 1;
}

int RunScriptFile(const std::filesystem::path& file, const std::filesystem::path& dataDir) {
    StageSetting st;
    ScriptVm vm;
    vm.DefineGameConstants(dataDir);
    RegisterStageNatives(vm, st);
    bool ok = vm.Run(Text(ReadResource(file)), file.filename().string());
    for (const auto& line : vm.Output()) std::printf("%s", line.c_str());
    PrintStageSetting(st);
    for (const auto& e : vm.Errors()) std::fprintf(stderr, "script: %s\n", e.c_str());
    return ok && vm.Errors().empty() ? 0 : 1;
}

namespace {

// Headless host for --mission: countdown (state START_COUNT_DOWN) for 5 s, then PLAYING. Logs requests.
struct LogHost : MissionScript::Host {
    float time = 0;
    int countdown = 0, playing = 0;
    std::string result;
    int GameState() override { return time < 5 ? countdown : playing; }
    void SetRebirthTime(int target, int type, float seconds) override {
        std::printf("mission: rebirth target=%d type=%d seconds=%g\n", target, type, seconds);
    }
    void MissionResult(const std::string& r) override {
        result = r;
        std::printf("mission: result %s\n", r.c_str());
    }
    void CloseMissionConditionText(int index) override { std::printf("mission: close condition text %d\n", index); }
    // Fixed test values: the player is White (POWER_COLOR_WHITE 1); kills White 3, Black 1.
    bool PlayerPowerColor(int& c) override { c = 1; return true; }
    bool TeamTotalKillCount(int color, int& kills) override {
        kills = color == 1 ? 3 : 1;
        return true;
    }
    bool BotSetMarchCastleMonument(int team, bool on) override {
        std::printf("mission: bots team %d march castle monument %d\n", team, on ? 1 : 0);
        return true;
    }
    bool BotSetEnableDamageCastleMonument(int team, bool on) override {
        std::printf("mission: bots team %d damage castle monument %d\n", team, on ? 1 : 0);
        return true;
    }
};

}  // namespace

int RunMissionCommand(const std::filesystem::path& campaignBres, const std::filesystem::path& dataDir, float seconds,
                      const std::string& winner, const std::string& post) {
    LogHost host;
    MissionScript m(host, dataDir);
    host.countdown = m.Constant("GAME_STATE_START_COUNT_DOWN");
    host.playing = m.Constant("GAME_STATE_PLAYING");
    bool ok = m.Load(LoadMissionSource(campaignBres), campaignBres.filename().string() + "#CM:mission00.nut") && m.Start();
    const float dt = 1.0f / 30;
    for (; ok && host.time < seconds; host.time += dt) m.Update(dt);
    std::printf("mission: t=%.2f running=%d callbacks=%zu\n", host.time, m.Running() ? 1 : 0, m.CallbackCount());
    if (ok && !post.empty()) {
        const int msg = m.Constant(post);
        if (msg < 0) {
            std::fprintf(stderr, "mission: unknown message %s\n", post.c_str());
            return 1;
        }
        std::printf("mission: post %s (%d)\n", post.c_str(), msg);
        m.Post(msg);
        for (int i = 0; i < 3; ++i) m.Update(dt);  // let the coroutine react
        std::printf("mission: callbacks=%zu result=%s running=%d\n", m.CallbackCount(), host.result.c_str(),
                    m.Running() ? 1 : 0);
    }
    if (!winner.empty()) {
        int msg = m.Constant(winner == "white" ? "MESSAGE_GAME_SET_WIN_WHITE" : "MESSAGE_GAME_SET_WIN_BLACK");
        std::printf("mission: post %s (%d)\n", winner == "white" ? "MESSAGE_GAME_SET_WIN_WHITE" : "MESSAGE_GAME_SET_WIN_BLACK", msg);
        m.Post(msg);
        std::printf("mission: callbacks=%zu result=%s\n", m.CallbackCount(), host.result.c_str());
    }
    for (const auto& line : m.Output()) std::printf("script> %s", line.c_str());
    for (const auto& e : m.Errors()) std::fprintf(stderr, "script: %s\n", e.c_str());
    return ok && m.Errors().empty() ? 0 : 1;
}

int CheckScripts(const std::filesystem::path& dataDir) {
    int files = 0, failures = 0, embedded = 0;
    size_t bytes = 0;
    auto check = [&](const std::string& text, const std::string& name) {
        ScriptVm vm;
        ++files;
        bytes += text.size();
        if (!vm.Compile(text, name)) {
            ++failures;
            for (const auto& e : vm.Errors()) std::printf("FAIL %s\n", e.c_str());
        }
    };
    std::vector<std::filesystem::path> paths;
    for (const auto& p : std::filesystem::recursive_directory_iterator(dataDir))
        if (p.is_regular_file()) paths.push_back(p.path());
    std::sort(paths.begin(), paths.end());
    for (const auto& p : paths) {
        const std::string ext = Lower(p.extension().string());
        const std::string rel = std::filesystem::relative(p, dataDir).string();
        if (ext == ".nut") {
            check(Text(ReadResource(p)), rel);
        } else if (ext == ".bres") {
            Bres b = LoadBres(p);
            for (const auto& e : b.entries)  // names like "CM:mission00.nut" are not paths; compare the suffix
                if (e.name.size() > 4 && Lower(e.name.substr(e.name.size() - 4)) == ".nut") {
                    ++embedded;
                    check(Text(e.data), rel + "#" + e.name);
                }
        }
    }
    std::printf("scripts: %d compiled (%d embedded in .bres, %zu bytes), %d failures\n", files, embedded, bytes, failures);
    return failures;
}

}  // namespace hw
