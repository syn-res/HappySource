#include "action.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "json.h"

namespace hw {
namespace {

ActionCommand ParseCommand(const Json& j) {
    using Op = ActionCommand::Op;
    ActionCommand c;
    c.cls = j["@class"].String();
    const std::string op = c.cls.substr(c.cls.rfind(':') == std::string::npos ? 0 : c.cls.rfind(':') + 1);
    static const std::map<std::string, Op> ops = {
        {"Anm", Op::Anm},         {"Frame", Op::Frame},           {"FrameEnd", Op::FrameEnd},
        {"LerpFrame", Op::LerpFrame}, {"TempSpeed", Op::TempSpeed}, {"Hit", Op::Hit},
        {"HitEnd", Op::HitEnd},   {"AttackWait", Op::AttackWait}, {"HitState", Op::HitState},
        {"HitDamage", Op::HitDamage}, {"RemoteRepeat", Op::RemoteRepeat},
    };
    auto it = ops.find(op);
    c.op = it != ops.end() ? it->second : Op::Event;
    // The first string argument and the first numeric argument, whatever their key.
    bool haveText = false, haveValue = false;
    for (const auto& [k, v] : j.Members()) {
        if (k == "@class") continue;
        if (v.type() == Json::Type::String && !haveText) c.text = v.String(), haveText = true;
        if (v.type() == Json::Type::Number && !haveValue) c.value = float(v.Number()), haveValue = true;
        if (v.type() == Json::Type::Bool) c.flag = v.Bool();
    }
    return c;
}

}  // namespace

void AttackBuffer::Update(bool pressed, float dt) {
    if (pressed && count < 4) {
        ++count;
        seconds = 0.5f;
    }
    if (seconds > 0) {
        seconds -= dt;
        if (seconds <= 0) {
            seconds = count > 0 ? 0.5f : 0.0f;
            count = 0;
        }
    }
}

void ActionSet::Load(const std::filesystem::path& dataDir, const std::string& classFile, const std::string& baseFile) {
    std::vector<std::string> files = {"player_common"};
    if (!baseFile.empty()) files.push_back(baseFile);
    files.push_back(classFile);
    for (const std::string& file : files) {
        Json j = LoadJson(dataDir / "json" / "action" / (file + ".json"));
        if (!j.IsObject()) throw std::runtime_error("bad action file " + file);
        for (const auto& [name, cmds] : j.Members()) {
            Action a;
            a.name = name;
            for (const auto& c : cmds.Items()) a.commands.push_back(ParseCommand(c));
            actions_[name] = std::move(a);
        }
    }
    Json detail = LoadJson(dataDir / "character" / "CharacterModelDetail.json");
    for (const auto& [clip, p] : detail["JsonCharacterModelDetail"]["motionParam_"].Members())
        if (p["isLoop_"].Bool()) loops_.insert(clip.substr(0, clip.rfind('.')));
}

void ActionSet::LoadFile(const std::filesystem::path& file) {
    Json j = LoadJson(file);
    if (!j.IsObject()) throw std::runtime_error("bad action file " + file.string());
    for (const auto& [name, cmds] : j.Members()) {
        Action a;
        a.name = name;
        for (const auto& c : cmds.Items()) a.commands.push_back(ParseCommand(c));
        actions_[name] = std::move(a);
    }
}

void ActionSet::Alias(const std::string& name, const std::string& existing) {
    auto it = actions_.find(existing);
    if (it == actions_.end()) return;
    Action a = it->second;
    a.name = name;
    actions_[name] = std::move(a);
}

const Action* ActionSet::Find(const std::string& name) const {
    auto it = actions_.find(name);
    return it == actions_.end() ? nullptr : &it->second;
}

const std::string& ActionRunner::Name() const {
    static const std::string none;
    return action_ ? action_->name : none;
}

float ActionRunner::PoseFrame() const {
    if (!clip_ || clip_->frames < 2) return 0;
    const float last = float(clip_->frames - 1);
    return loop_ ? frame_ : std::min(frame_, last - 0.001f);
}

void ActionRunner::Start(const ActionSet& set, const Action* action, const ClipLookup& clips, const EventSink& events) {
    action_ = action;
    pc_ = 0;
    finished_ = action == nullptr;
    rate_ = 1;
    remoteRepeat_ = false;
    waitFrame_ = -1;
    waitEnd_ = false;
    chainReady_ = false;
    hits_.clear();
    hitState_ = "NEUTRAL";  // ASSUMPTION: each action starts neutral unless it sets HitState itself
    if (action) Run(set, clips, events);
}

void ActionRunner::Update(float dt, const ActionSet& set, const ClipLookup& clips, const EventSink& events) {
    if (!action_) return;
    frame_ += dt * FramesPerSecond * rate_;
    if (clip_ && loop_ && clip_->frames > 1 && !waitEnd_ && waitFrame_ < 0) {
        frame_ = std::fmod(frame_, float(clip_->frames - 1));
    }
    if (!finished_) Run(set, clips, events);
}

void ActionRunner::Run(const ActionSet& set, const ClipLookup& clips, const EventSink& events) {
    using Op = ActionCommand::Op;
    const float last = clip_ && clip_->frames > 1 ? float(clip_->frames - 1) : 0.0f;
    if (waitFrame_ >= 0) {
        if (frame_ < waitFrame_) return;
        waitFrame_ = -1;
    }
    if (waitEnd_) {
        if (frame_ < last) return;
        waitEnd_ = false;
        if (loop_) {  // looping actions (stand, run, guard) start over
            frame_ = std::fmod(frame_, std::max(1.0f, last));
            pc_ = 0;
        } else {
            finished_ = true;
            return;
        }
    }
    while (pc_ < action_->commands.size()) {
        const ActionCommand& c = action_->commands[pc_++];
        switch (c.op) {
            case Op::Anm:
                clip_ = clips(c.text);
                loop_ = set.Loops(c.text) && !remoteRepeat_;
                frame_ = c.value;
                break;
            case Op::Frame:
                if (frame_ < c.value) {
                    waitFrame_ = c.value;
                    return;
                }
                break;
            case Op::FrameEnd: {
                const float end = clip_ && clip_->frames > 1 ? float(clip_->frames - 1) : 0.0f;
                if (frame_ < end) {
                    waitEnd_ = true;
                    return;
                }
                if (loop_) {
                    frame_ = 0;
                    pc_ = 0;
                    return;  // resume next update
                }
                finished_ = true;
                return;
            }
            case Op::TempSpeed: rate_ = c.value > 0 ? c.value : 1; break;
            case Op::Hit:  // several volumes can be open at once (e.g. H_DSpin01 + H_DSpin01L)
                if (std::find(hits_.begin(), hits_.end(), c.text) == hits_.end()) hits_.push_back(c.text);
                ++hitSerial_;
                break;
            case Op::HitEnd: hits_.clear(); break;
            case Op::AttackWait:
                // 608500: wait in the command until the motion reaches wait_, then unlock the chain.
                // A clip that ends first completes the command without unlocking another swing.
                if (clip_ && std::ceil(frame_) >= float(clip_->frames) - 1.0f) break;
                if (chainReady_ || frame_ < c.value) {
                    --pc_;
                    return;
                }
                chainReady_ = true;
                break;
            case Op::HitState: hitState_ = c.text; break;
            case Op::HitDamage: damageable_ = c.flag; break;
            case Op::LerpFrame: break;  // NOT YET: pose blending between actions
            case Op::RemoteRepeat: remoteRepeat_ = true; break;
            case Op::Event: break;
        }
        if (c.op == Op::Event || c.op == Op::Hit) events(c);
    }
    finished_ = true;  // ran off the end without FrameEnd
}

}  // namespace hw
