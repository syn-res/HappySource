#include "script.h"

#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <regex>
#include <sstream>

#include <squirrel.h>
#include <sqstdaux.h>
#include <sqstdmath.h>
#include <sqstdstring.h>

#include "bfbr.h"

namespace hw {
namespace {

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

// Generic native trampoline: free variable 0 is the NativeSlot pointer.
SQInteger CallNative(HSQUIRRELVM v) {
    SQUserPointer p = nullptr;
    const SQInteger top = sq_gettop(v);
    sq_getuserpointer(v, top, &p);  // the free variable is pushed after the arguments
    auto* slot = static_cast<ScriptVm::NativeSlot*>(p);
    std::vector<std::string> strings;
    std::vector<long long> ints;
    for (SQInteger i = 2; i < top; ++i) {  // 1 = this
        switch (sq_gettype(v, i)) {
        case OT_STRING: {
            const SQChar* s = nullptr;
            sq_getstring(v, i, &s);
            strings.emplace_back(s);
            break;
        }
        case OT_INTEGER: {
            SQInteger n = 0;
            sq_getinteger(v, i, &n);
            ints.push_back(n);
            break;
        }
        case OT_BOOL: {
            SQBool b = SQFalse;
            sq_getbool(v, i, &b);
            ints.push_back(b ? 1 : 0);
            break;
        }
        default:
            return sq_throwerror(v, (slot->name + ": unsupported argument type").c_str());
        }
    }
    std::string err = slot->fn(strings, ints);
    if (!err.empty()) return sq_throwerror(v, (slot->name + ": " + err).c_str());
    return 0;
}

}  // namespace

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

ScriptVm::~ScriptVm() { sq_close(v_); }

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
    bool ok = SQ_SUCCEEDED(sq_compilebuffer(v_, source.data(), SQInteger(source.size()), sourceName.c_str(), SQTrue));
    sq_settop(v_, top);
    return ok;
}

bool ScriptVm::Run(const std::string& source, const std::string& sourceName) {
    const SQInteger top = sq_gettop(v_);
    bool ok = SQ_SUCCEEDED(sq_compilebuffer(v_, source.data(), SQInteger(source.size()), sourceName.c_str(), SQTrue));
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

std::string Text(const Bytes& b) { return std::string(b.begin(), b.end()); }

// sq_startup.nut holds the script-visible constants (POWER_COLOR_*, RULE_BUILDING_STATE_*).
void DefineStartupConstants(ScriptVm& vm, const std::filesystem::path& dataDir) {
    std::filesystem::path p = dataDir / "nut" / "sq_startup.nut";
    if (!std::filesystem::exists(p)) {
        vm.AddError("missing " + p.string());
        return;
    }
    vm.DefineLiteralConstants(Text(ReadResource(p)), "nut\\sq_startup.nut");
}

}  // namespace

StageSetting RunStageSetting(const Bres& stage, const std::filesystem::path& dataDir, int settingId) {
    StageSetting out;
    const BresEntry* nut = stage.Find("stage_setting.nut");
    if (!nut) return out;
    ScriptVm vm;
    DefineStartupConstants(vm, dataDir);
    vm.Register("SetGimmickColor", [&](const auto& s, const auto& n) -> std::string {
        if (s.size() != 1 || n.size() != 1) return "expects (tag, color)";
        out.colours[s[0]] = int(n[0]);
        return {};
    });
    vm.Register("SetGimmickBuild", [&](const auto& s, const auto& n) -> std::string {
        if (s.size() != 1 || n.size() != 1) return "expects (tag, state)";
        out.builds[s[0]] = int(n[0]);
        return {};
    });
    vm.Register("SetGimmickDisable", [&](const auto& s, const auto& n) -> std::string {
        if (s.size() != 1 || !n.empty()) return "expects (tag)";
        out.disabled.push_back(s[0]);
        return {};
    });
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

int CheckScripts(const std::filesystem::path& dataDir) {
    int files = 0, failures = 0;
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
    int embedded = 0;
    for (const auto& p : paths) {
        const std::string ext = Lower(p.extension().string());
        const std::string rel = std::filesystem::relative(p, dataDir).string();
        if (ext == ".nut") {
            check(Text(ReadResource(p)), rel);
        } else if (ext == ".bres") {
            Bres b = LoadBres(p);
            for (const auto& e : b.entries)
                if (Lower(std::filesystem::path(e.name).extension().string()) == ".nut") {
                    ++embedded;
                    check(Text(e.data), rel + "#" + e.name);
                }
        }
    }
    std::printf("scripts: %d compiled (%d embedded in .bres, %zu bytes), %d failures\n", files, embedded, bytes, failures);
    return failures;
}

}  // namespace hw
