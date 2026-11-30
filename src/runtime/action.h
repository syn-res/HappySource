// Character action scripts (Data/json/action/player_*.json): per-action command lists that the original
// engine steps frame by frame (tll::actor::command::Anm/Frame/FrameEnd, command::Hit/HitEnd/AttackWait, ...).
// Format and semantics: docs/ACTION_FORMAT.md.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "anim.h"

namespace hw {

struct ActionCommand {
    enum class Op {
        Anm,         // animeName_, frame_: start a clip
        Frame,       // frame_: wait until the clip reaches this frame
        FrameEnd,    // wait for the clip's end (looping clips restart the action)
        LerpFrame,   // lerpFrame_: blend frames into the next Anm
        RemoteRepeat,  // the action plays its clip once (even a looping one) and finishes; the game repeats it
                       // while the button stays held (mage shots, double spinning). INFERRED semantics.
        TempSpeed,   // rate_: playback rate for the rest of the action
        Hit,         // hitName_: open a hit volume (PlayerHitParam)
        HitEnd,      // close it
        AttackWait,  // wait_: from this frame the next attack may chain
        HitState,    // hitState_: NEUTRAL / GUARD / STRONG / AIR
        HitDamage,   // isEnable_: can be damaged
        Event,       // anything else (sound, voice, effect, camera shake, vibration...): reported, not executed here
    };
    Op op = Op::Event;
    std::string cls;    // original @class
    std::string text;   // name argument (animeName_, hitName_, hitState_, paramName_, ...)
    float value = 0;    // numeric argument (frame_, wait_, rate_, seId_, ...)
    bool flag = false;  // isEnable_ / isLoop_
};

struct Action {
    std::string name;
    std::vector<ActionCommand> commands;
};

// The player stores a count and one lifetime shared by all pending melee presses (PC 1.70, 6A4B80).
struct AttackBuffer {
    int count = 0;
    float seconds = 0;
    void Update(bool pressed, float dt);
};

class ActionSet {
public:
    // Loads player_common.json, then the class file (e.g. player_warrior.json) whose actions replace
    // same-named common ones, and the clip loop flags (CharacterModelDetail motionParam_ isLoop_).
    // baseFile (optional) sits between common and the class: the advanced classes build on a base class.
    void Load(const std::filesystem::path& dataDir, const std::string& classFile, const std::string& baseFile = {});
    // One action file by path (e.g. json/gimmick/gimmick_robot.json); no player_common.
    void LoadFile(const std::filesystem::path& file);
    void Alias(const std::string& name, const std::string& existing);  // name runs existing's commands
    void MarkLoop(const std::string& clipName) { loops_.insert(clipName); }
    const Action* Find(const std::string& name) const;
    bool Loops(const std::string& clipName) const { return loops_.count(clipName) != 0; }
    size_t Size() const { return actions_.size(); }

private:
    std::map<std::string, Action> actions_;
    std::set<std::string> loops_;
};

// Steps one action for one character.
class ActionRunner {
public:
    using ClipLookup = std::function<const Clip*(const std::string& animeName)>;
    using EventSink = std::function<void(const ActionCommand&)>;

    void Start(const ActionSet& set, const Action* action, const ClipLookup& clips, const EventSink& events);
    // Advances by dt seconds at FramesPerSecond (times TempSpeed) and executes due commands.
    void Update(float dt, const ActionSet& set, const ClipLookup& clips, const EventSink& events);
    // Action frames per second. Stock PC 1.70 steps once per 1/30 s (GameSetting frameSync 1, framePerSec 30;
    // work/claude/extract_20261110/FINDINGS.md 18) and advances one action frame per step: 30. Revival's default
    // [Fps60] enabled, boost_frame 2 runs 60 steps/s: OBSERVED 60 action frames/s (warrior chain 2.0x faster than at
    // 30, castle gate rise 1.4 s; work/claude/goal/video/REVIVAL_PLAY_2026-11-15.md). Default 60 (Revival reference);
    // --action-fps 30 restores stock timing.
    static inline float FramesPerSecond = 60.0f;

    const Action* action() const { return action_; }
    const std::string& Name() const;
    const Clip* clip() const { return clip_; }
    float PoseFrame() const;               // frame to sample (clamped for one-shot clips)
    bool Finished() const { return finished_; }
    const std::vector<std::string>& ActiveHits() const { return hits_; }  // open hit volumes (HitEnd closes all)
    int HitSerial() const { return hitSerial_; }            // changes on every Hit command
    bool ChainReady() const { return chainReady_; }
    const std::string& HitState() const { return hitState_; }
    bool Damageable() const { return damageable_; }

private:
    void Run(const ActionSet& set, const ClipLookup& clips, const EventSink& events);

    const Action* action_ = nullptr;
    size_t pc_ = 0;
    const Clip* clip_ = nullptr;
    bool loop_ = false, finished_ = false, damageable_ = true, remoteRepeat_ = false;
    float frame_ = 0, rate_ = 1, waitFrame_ = -1;
    bool chainReady_ = false;
    bool waitEnd_ = false;
    std::vector<std::string> hits_;
    std::string hitState_ = "NEUTRAL";
    int hitSerial_ = 0;
};

}  // namespace hw
