// Squirrel 2.1.1 script host: runs the game's original .nut sources (CP932 text) in the vendored upstream VM.
// Natives are added from calls the original scripts actually make. A call to a native that is not implemented
// raises a Squirrel error ("the index 'X' does not exist"), which is reported, never silently ignored.
// Implementation: sqhost.cpp. Native enum constants: script_consts.inc (generated, INFERRED values).
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bres.h"

struct SQVM;

namespace hw {

struct ScriptValue {
    enum class Type { Null, Bool, Int, Float, String } type = Type::Null;
    long long i = 0;
    double f = 0;
    std::string s;

    static ScriptValue Bool(bool b) { ScriptValue v; v.type = Type::Bool; v.i = b; return v; }
    static ScriptValue Int(long long n) { ScriptValue v; v.type = Type::Int; v.i = n; return v; }
    static ScriptValue Float(double x) { ScriptValue v; v.type = Type::Float; v.f = x; return v; }
    double Number() const { return type == Type::Float ? f : double(i); }
};

class ScriptVm {
public:
    ScriptVm();
    ~ScriptVm();
    ScriptVm(const ScriptVm&) = delete;
    ScriptVm& operator=(const ScriptVm&) = delete;

    // Literal "NAME <- value;" assignments from an original script (sq_startup.nut defines POWER_COLOR_*,
    // RULE_BUILDING_STATE_* this way). Statements that need engine natives are skipped. Returns names defined.
    std::vector<std::string> DefineLiteralConstants(const std::string& source, const std::string& sourceName);
    // sq_startup.nut literals plus the inferred native enum constants (script_consts.inc).
    void DefineGameConstants(const std::filesystem::path& dataDir);

    // Compiles and runs a script at root scope. Errors go to Errors(); returns false on failure.
    bool Run(const std::string& source, const std::string& sourceName);
    // Compiles without running.
    bool Compile(const std::string& source, const std::string& sourceName);
    // Calls a root function with one table argument {key = int}. Missing function -> false, no error.
    bool CallWithSeed(const std::string& function, const std::map<std::string, int>& seed);
    // Calls a root function without arguments. Missing function -> error.
    bool Call(const std::string& function);
    bool HasRoot(const std::string& name);
    std::vector<std::string> RootStringArray(const std::string& name);

    // Coroutines: StartThread runs a root function in a new Squirrel thread until it returns or calls suspend();
    // several threads can be suspended at once (the mission's main thread and its callbacks, as the original runs
    // callbacks as script threads). Resume() continues every suspended thread once. Running(): any suspended.
    // CurrentThread() identifies the thread whose code is executing (per-thread waits), nullptr outside.
    bool StartThread(const std::string& function);
    bool Resume();
    bool Running() const;
    const void* CurrentThread() const { return current_; }

    // Native: arguments exclude `this`; set ret for a return value. Returns an error message, or empty.
    using Native = std::function<std::string(const std::vector<ScriptValue>& args, ScriptValue& ret)>;
    void Register(const std::string& name, Native fn);

    const std::vector<std::string>& Errors() const { return errors_; }
    const std::vector<std::string>& Output() const { return output_; }
    void ClearOutput() { output_.clear(); }

    // Internal: used by the C callbacks.
    void AddError(std::string e) { errors_.push_back(std::move(e)); }
    void AddOutput(std::string s) { output_.push_back(std::move(s)); }
    struct NativeSlot {
        std::string name;
        Native fn;
    };

private:
    SQVM* v_ = nullptr;
    struct ThreadRef;
    std::vector<std::unique_ptr<ThreadRef>> threads_;
    const void* current_ = nullptr;
    std::vector<std::unique_ptr<NativeSlot>> natives_;
    std::vector<std::string> errors_, output_;
};

// Result of the stage's original stage_setting.nut: GimmickDisable(stage_seed) then GimmickSetting(stage_seed).
struct StageSetting {
    std::map<std::string, int> colours;  // tag -> POWER_COLOR_* (BLACK 0, WHITE 1, UNKNOWN 2; sq_startup.nut)
    std::map<std::string, int> builds;   // tag -> RULE_BUILDING_STATE_* (COMPLETE 0, MATERIALS 1, BROKEN 2)
    std::vector<std::string> disabled;   // SetGimmickDisable tags
    std::vector<std::string> gimmickFiles;  // gStageGimmickFileList entries (without .bres)
    std::vector<std::string> errors;
    bool ran = false;
};

StageSetting RunStageSetting(const Bres& stage, const std::filesystem::path& dataDir, int settingId);

// Campaign mission script (Data/campaign/*/cam_*.bres#CM:mission00.nut): loadMission(), then startMission() as a
// coroutine resumed once per game frame. The game supplies state and receives the script's requests.
class MissionScript {
public:
    struct Host {
        virtual ~Host() = default;
        virtual int GameState() = 0;  // GAME_STATE_* value (script_consts.inc)
        virtual void SetRebirthTime(int target, int type, float seconds) = 0;  // SCR_REBIRTH_TARGET_*/TYPE_*
        virtual void MissionResult(const std::string& result) = 0;  // "clear", "failure", "success"
        virtual void CloseMissionConditionText(int index) = 0;
        // Optional (arena WARS scripts). Returning false makes the native raise "not supported by host".
        virtual bool PlayerPowerColor(int& color) { (void)color; return false; }   // POWER_COLOR_*
        virtual bool TeamTotalKillCount(int color, int& kills) { (void)color; (void)kills; return false; }
        virtual bool BotSetMarchCastleMonument(int team, bool on) { (void)team; (void)on; return false; }
        virtual bool BotSetEnableDamageCastleMonument(int team, bool on) { (void)team; (void)on; return false; }
        // Every other scr_* native: handled by the game (true), else the script gets "not supported by host".
        // A returned string is an argument error.
        virtual bool Call(const std::string& name, const std::vector<ScriptValue>& args, ScriptValue& ret, std::string& error) {
            (void)name, (void)args, (void)ret, (void)error;
            return false;
        }
    };

    MissionScript(Host& host, const std::filesystem::path& dataDir);
    ~MissionScript();
    bool Load(const std::string& source, const std::string& sourceName);  // runs the file, then loadMission()
    bool Start();                    // startMission() as a coroutine
    void Update(float dt);           // timers, then resumes the coroutine
    void Post(int message);  // MESSAGE_* value: fires matching scr_SetMessageCallback entries ("PostMessage" is a windows.h macro)
    // Event callbacks registered by the scr_Set*Callback / scr_Add*Callback natives: kind "trapin" / "trapout" (trap
    // id), "gate" (POWER_COLOR_*), "buildmonu" / "breakmonu" (tag), "useskill" / "curskill" (SCR_* skill), "enchant"
    // (ENCHANT_*), "camrot", "standby" / "target" (bot id). Matching callbacks start as threads on the next Update.
    void Fire(const std::string& kind, long long param = 0, const std::string& tag = {});
    bool HasCallback(const std::string& kind, long long param = 0) const;
    int Constant(const std::string& name) const;  // value of a defined constant, or -1

    bool Running() const { return vm_.Running(); }
    const std::vector<std::string>& Errors() const { return vm_.Errors(); }
    const std::vector<std::string>& Output() const { return vm_.Output(); }
    void ClearOutput() { vm_.ClearOutput(); }
    size_t CallbackCount() const { return callbacks_.size(); }

private:
    struct Callback {
        std::string function;
        long long id;
        int type;     // CB_TYPE_*
        int message;  // MESSAGE_* (-1 for the event kinds)
        std::string kind;  // "" = message callback, else an event kind (Fire)
        long long param = 0;
        std::string tag;
        float time = 0;    // timer callbacks: seconds left
    };
    std::vector<std::string> pendingStarts_;  // callback functions to start as threads
    std::map<const void*, float> waits_;      // scr_WaitStart per thread
    Host& host_;
    ScriptVm vm_;
    std::vector<Callback> callbacks_;
    float wait_ = 0;
    std::map<std::string, int> constants_;
};

// Loads the mission script from a campaign container (first CM:mission00.nut).
std::string LoadMissionSource(const std::filesystem::path& campaignBres, const std::string& entry = "CM:mission00.nut");

// CLI helpers (process exit codes): print a stage's setting result; run a script file with the stage natives
// (errors -> stderr); run a campaign mission headless for some seconds, posting a win message at the end.
int RunStageSettingCommand(const std::filesystem::path& bres, const std::filesystem::path& dataDir, int settingId);
int RunScriptFile(const std::filesystem::path& file, const std::filesystem::path& dataDir);
// winner "white"/"black" posts MESSAGE_GAME_SET_WIN_*; post names another MESSAGE_* to send at the end.
int RunMissionCommand(const std::filesystem::path& campaignBres, const std::filesystem::path& dataDir, float seconds,
                      const std::string& winner, const std::string& post = {});

// Compiles every original script: Data/**/*.nut and .nut entries inside every .bres. Prints a summary.
// Returns the number of failures.
int CheckScripts(const std::filesystem::path& dataDir);

}  // namespace hw
