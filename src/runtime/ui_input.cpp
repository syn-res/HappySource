#include "ui_input.h"

#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <cstdlib>

namespace hw {

namespace {

// RVA 0x13A1CD0: char[42][32], indexed by SE_SYS id (read by 0x3354F0, which rejects id >= 0x2A).
const char* const kSystemSe[42] = {
    "SE000000", "SE000050", "SE000100", "SE000150", "SE000200", "SE000250", "SE000300", "SE000800", "SE000850",
    "SE000900", "SE000350", "SE000400", "SE000450", "SE000500", "SE000550", "SE000560", "SE000570", "SE000600",
    "SE000650", "SE000970", "SE000980", "JIN00005", "SE000050", "SE010100", "SE010150", "SE010200", "SE010250",
    "SE010260", "SE010300", "SE020000", "SE020050", "SE020100", "SE020150", "SE030050", "SE030000", "SE000300",
    "JIN20000", "JIN10025", "SE030150", "SE030100", "SE010000", "SE000960"};

// The movies' SE_SYS_* constants (UI_main/multiplay_true.sgfx: SE_SYS_MOVE_CURSOR 0 .. SE_SYS_NIKU_USE 40,
// _SE_SYS_MAX 41); id 41 is SE_SYS_COUNT_DOWN in the native registration (0x336AFB).
const char* const kSystemSeNames[42] = {
    "SE_SYS_MOVE_CURSOR", "SE_SYS_OK", "SE_SYS_CANCEL", "SE_SYS_PAGE", "SE_SYS_WIN_IN", "SE_SYS_WIN_OUT",
    "SE_SYS_WIN_OPEN", "SE_SYS_CHANGE_TAB", "SE_SYS_NORMAL_DIALOG", "SE_SYS_WARNING_DIALOG", "SE_SYS_ERROR1",
    "SE_SYS_CHAR", "SE_SYS_SUCCESS", "SE_SYS_FAIL", "SE_SYS_COIN1", "SE_SYS_COIN2", "SE_SYS_COIN3",
    "SE_SYS_SLOT_START", "SE_SYS_SLOT_ROLL", "SE_SYS_CAMERA_ZOOM_IN", "SE_SYS_CAMERA_ZOOM_OUT", "SE_SYS_TITLE_LOGO",
    "SE_SYS_TITLE_START", "SE_SYS_GET_POINT", "SE_SYS_DISP_STATUS", "SE_SYS_GAUGE_UP", "SE_SYS_DRUM", "SE_SYS_FUSE",
    "SE_SYS_DRUM_END", "SE_SYS_ITEM_ARRANGE_START", "SE_SYS_ITEM_ARRANGE_NOW", "SE_SYS_ITEM_ARRANGE_SUCCESS",
    "SE_SYS_ITEM_ARRANGE_FAIL", "SE_SYS_DISP_BUNNER", "SE_SYS_SKILL_CHANGE", "SE_SYS_SORT_CHANGE", "SE_SYS_RANKUP",
    "SE_SYS_LEAGUE", "SE_SYS_PRIZE_STEP", "SE_SYS_PRIZE_GET", "SE_SYS_NIKU_USE", "SE_SYS_COUNT_DOWN"};

const struct {
    const char* name;
    int code;
} kKeyNames[] = {
    {"up", 38},       {"down", 40},    {"left", 37},   {"right", 39},    {"enter", 13},     {"esc", 27},
    {"space", 32},    {"backspace", 8}, {"tab", 9},     {"home", 36},     {"end", 35},       {"pageup", 33},
    {"pagedown", 34}, {"a", kPadA},    {"b", kPadB},   {"x", kPadX},     {"y", kPadY},      {"lb", kPadLB},
    {"lt", kPadLT},   {"l3", kPadL3},  {"rb", kPadRB}, {"rt", kPadRT},   {"r3", kPadR3},    {"start", kPadStart},
    {"back", kPadBack}, {"rleft", kPadRLeft}, {"rdown", kPadRDown}, {"rup", kPadRUp}, {"rright", kPadRRight},
};

constexpr float kRepeatDelay = 0.40f, kRepeatPeriod = 0.10f;  // ASSUMED

}  // namespace

const char* SystemSeCue(int id) { return id >= 0 && id < 42 ? kSystemSe[id] : nullptr; }
const char* SystemSeName(int id) { return id >= 0 && id < 42 ? kSystemSeNames[id] : nullptr; }

bool PadStateByName(const std::string& name, XINPUT_GAMEPAD& g) {
    g = {};
    const struct {
        const char* name;
        WORD bit;
    } kButtons[] = {{"dup", XINPUT_GAMEPAD_DPAD_UP}, {"ddown", XINPUT_GAMEPAD_DPAD_DOWN},
                    {"dleft", XINPUT_GAMEPAD_DPAD_LEFT}, {"dright", XINPUT_GAMEPAD_DPAD_RIGHT},
                    {"a", XINPUT_GAMEPAD_A}, {"b", XINPUT_GAMEPAD_B}, {"x", XINPUT_GAMEPAD_X}, {"y", XINPUT_GAMEPAD_Y},
                    {"lb", XINPUT_GAMEPAD_LEFT_SHOULDER}, {"rb", XINPUT_GAMEPAD_RIGHT_SHOULDER},
                    {"start", XINPUT_GAMEPAD_START}, {"back", XINPUT_GAMEPAD_BACK}};
    for (const auto& b : kButtons)
        if (name == b.name) return g.wButtons = b.bit, true;
    if (name == "lup") return g.sThumbLY = 32767, true;   // left stick, full deflection
    if (name == "ldown") return g.sThumbLY = -32768, true;
    if (name == "lleft") return g.sThumbLX = -32768, true;
    if (name == "lright") return g.sThumbLX = 32767, true;
    if (name == "lt") return g.bLeftTrigger = 255, true;
    if (name == "rt") return g.bRightTrigger = 255, true;
    return false;
}

int KeyCodeByName(const std::string& name) {
    for (const auto& k : kKeyNames)
        if (name == k.name) return k.code;
    char* end = nullptr;
    const long v = std::strtol(name.c_str(), &end, 10);
    return !name.empty() && end && *end == 0 ? int(v) : 0;
}

std::string KeyName(int code) {
    for (const auto& k : kKeyNames)
        if (k.code == code) return k.name;
    return std::to_string(code);
}

std::vector<InputStep> ParseInputScript(const std::string& spec) {
    std::vector<InputStep> out;
    size_t pos = 0;
    while (pos <= spec.size()) {
        size_t comma = spec.find(',', pos);
        std::string s = spec.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        s.erase(0, s.find_first_not_of(' '));
        s.erase(s.find_last_not_of(' ') + 1);
        if (!s.empty()) {
            InputStep st;
            st.text = s;
            if (s.rfind("wait:", 0) == 0) {
                st.frames = std::atoi(s.c_str() + 5);
            } else if (s.rfind("hold:", 0) == 0) {
                const size_t c = s.find(':', 5);
                st.hold = true;
                st.code = KeyCodeByName(s.substr(5, c == std::string::npos ? std::string::npos : c - 5));
                st.frames = c == std::string::npos ? 30 : std::atoi(s.c_str() + c + 1);
            } else {
                st.code = KeyCodeByName(s);
            }
            if (st.code || st.frames) out.push_back(st);
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

std::vector<KeyTransition> PadInput::Poll(float dt) {
    XINPUT_STATE st = {};
    connected = XInputGetState(0, &st) == ERROR_SUCCESS;
    return Update(connected ? &st.Gamepad : nullptr, dt);
}

std::vector<KeyTransition> PadInput::Update(const XINPUT_GAMEPAD* pad, float dt) {
    std::vector<KeyTransition> out;
    std::vector<int> now;
    if (pad) {
        const XINPUT_GAMEPAD& g = *pad;
        const struct {
            WORD bit;
            int code;
        } buttons[] = {{XINPUT_GAMEPAD_A, kPadA},           {XINPUT_GAMEPAD_B, kPadB},
                       {XINPUT_GAMEPAD_X, kPadX},           {XINPUT_GAMEPAD_Y, kPadY},
                       {XINPUT_GAMEPAD_LEFT_SHOULDER, kPadLB}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, kPadRB},
                       {XINPUT_GAMEPAD_LEFT_THUMB, kPadL3}, {XINPUT_GAMEPAD_RIGHT_THUMB, kPadR3},
                       {XINPUT_GAMEPAD_START, kPadStart},   {XINPUT_GAMEPAD_BACK, kPadBack},
                       {XINPUT_GAMEPAD_DPAD_UP, 38},        {XINPUT_GAMEPAD_DPAD_DOWN, 40},
                       {XINPUT_GAMEPAD_DPAD_LEFT, 37},      {XINPUT_GAMEPAD_DPAD_RIGHT, 39}};
        for (const auto& b : buttons)
            if (g.wButtons & b.bit) now.push_back(b.code);
        if (g.bLeftTrigger > 128) now.push_back(kPadLT);
        if (g.bRightTrigger > 128) now.push_back(kPadRT);
        constexpr int kStick = 16384;  // half deflection (ASSUMED threshold)
        if (g.sThumbLY > kStick) now.push_back(38);
        if (g.sThumbLY < -kStick) now.push_back(40);
        if (g.sThumbLX < -kStick) now.push_back(37);
        if (g.sThumbLX > kStick) now.push_back(39);
        if (g.sThumbRY > kStick) now.push_back(kPadRUp);
        if (g.sThumbRY < -kStick) now.push_back(kPadRDown);
        if (g.sThumbRX < -kStick) now.push_back(kPadRLeft);
        if (g.sThumbRX > kStick) now.push_back(kPadRRight);
    }
    std::sort(now.begin(), now.end());
    now.erase(std::unique(now.begin(), now.end()), now.end());
    for (size_t i = 0; i < held_.size();) {  // releases
        if (!std::binary_search(now.begin(), now.end(), held_[i].code)) {
            out.push_back({held_[i].code, false});
            held_.erase(held_.begin() + std::ptrdiff_t(i));
        } else {
            ++i;
        }
    }
    for (int c : now) {
        auto it = std::find_if(held_.begin(), held_.end(), [c](const Held& h) { return h.code == c; });
        if (it == held_.end()) {
            held_.push_back({c, 0, kRepeatDelay});
            out.push_back({c, true});
        } else {
            it->time += dt;
            if (it->time >= it->nextRepeat) {
                it->nextRepeat += kRepeatPeriod;
                out.push_back({c, true});  // repeat: a press while already down (CLIK reports keyHold)
            }
        }
    }
    return out;
}

}  // namespace hw
