// Host input for the original GFx menu movies: keyboard and XInput pad -> Flash key codes, and the system sound
// table behind the movies' ExternalInterface.call("ShotSe", scene, SE_SYS_*).
//
// Key codes are the ones the movies themselves expect (UI_main/multiplay_true.sgfx constants; CLIK InputDelegate
// inputToNav): keyboard keys arrive as their VK codes (Enter 13, Esc 27, Space 32, arrows 37-40, Backspace 8, Tab 9,
// Home 36, End 35, PageUp 33, PageDown 34, letters 65-90); pad buttons as A 96, B 97, X 98, Y 99, LB 100, LT 101,
// L3 102, RB 103, RT 104, R3 105, Start 106, Back 107; left stick / d-pad as the arrow keys; right stick as
// 72 (left), 74 (down), 75 (up), 76 (right). In those movies ENTER and GAMEPAD_A share the navigation code
// "enter-gamepad_A", ESCAPE and GAMEPAD_B share "escape-gamepad_B".
#pragma once

#include <windows.h>
#include <xinput.h>

#include <string>
#include <vector>

namespace hw {

enum PadKey : int {
    kPadA = 96, kPadB = 97, kPadX = 98, kPadY = 99, kPadLB = 100, kPadLT = 101, kPadL3 = 102, kPadRB = 103,
    kPadRT = 104, kPadR3 = 105, kPadStart = 106, kPadBack = 107,
    kPadRLeft = 72, kPadRDown = 74, kPadRUp = 75, kPadRRight = 76,
};

// SE_SYS_* id (0..41) -> cue name. Native table at RVA 0x13A1CD0 (42 x char[32]) read by 0x3354F0; ids >= 42
// return nullptr (the native returns -1).
const char* SystemSeCue(int id);
// SE_SYS_* name for an id (the movies' own constants: SE_SYS_MOVE_CURSOR 0 .. SE_SYS_COUNT_DOWN 41).
const char* SystemSeName(int id);

struct KeyTransition {
    int code;
    bool down;
};

// XInput pad 0. Each Poll returns press/release transitions; a held direction or button repeats its press like
// keyboard auto-repeat (ASSUMED 0.40 s delay, 0.10 s period; the native repeat timing is not recovered).
class PadInput {
public:
    std::vector<KeyTransition> Poll(float dt);
    // The translation behind Poll for a given XInput state (nullptr = no pad): buttons, d-pad, sticks, triggers.
    std::vector<KeyTransition> Update(const XINPUT_GAMEPAD* pad, float dt);
    bool connected = false;

private:
    struct Held {
        int code;
        float time;
        float nextRepeat;
    };
    std::vector<Held> held_;
};

// Scripted input for tests and logs: comma-separated steps. A step is a key name (up down left right enter esc
// space backspace tab a b x y lb lt l3 rb rt r3 start back rleft rdown rup rright), a number (raw key code),
// "hold:NAME:N" (press, N frames of auto-repeat presses, release), or "wait:N" (N frames).
struct InputStep {
    int code = 0;      // 0 for wait
    int frames = 0;    // wait length, or hold length
    bool hold = false;
    std::string text;  // as written
};
std::vector<InputStep> ParseInputScript(const std::string& spec);
int KeyCodeByName(const std::string& name);  // 0 if unknown
// A synthetic XInput state for scripted pad input (--pad-input): dup ddown dleft dright (d-pad), lup ldown lleft
// lright (left stick), a b x y lb rb lt rt start back. False if the name is unknown.
bool PadStateByName(const std::string& name, XINPUT_GAMEPAD& g);
std::string KeyName(int code);               // "enter", "a", "down", or the number

}  // namespace hw
