// Help & Options screen: the original UI_option/option.sgfx bound to the save profile's settings. The contract is
// read from the movie's own code (work/claude/goal/options/as; docs/UI_REBUILD.md "Options and help"):
//   _root.fromApp = "WINDOWS"; _root.settingData = { value: {cameraReverse, BGMVolume, SEVolume, voiceVolume, bright,
//   hud}, initialize(), checkOrigin(), rollback(), save(callback), setCameraReverse(e) / setBGMVolume(e) /
//   setSEVolume(e) / setVoiceVolume(e) / setBright(e) / setHud(e) (each control's "change" event) };
//   _root.languageData; _root.close() (each page's "end" listener); start with _global.startup("menu").
// Not recovered from the executable (INFERRED from the movie): the exact native method set and value ranges; the
// change event's value field (slider `value` / stepper `selectedIndex`); the save callback timing (next tick).
#pragma once

#include <functional>
#include <string>

#include "as2.h"
#include "save_profile.h"

namespace hw {

class SgfxPlayer;

class OptionsScreen {
public:
    OptionsScreen(As2Vm& vm, SgfxPlayer& player, SaveProfile& save) : vm_(vm), player_(player), save_(save) {}
    void Bind();   // before the first frame
    void Start(const std::string& mode = "menu");  // _global.startup(mode)
    void Frame();  // deferred save callback
    std::function<void(const std::string&)> log;
    std::function<void()> done;                                       // _root.close
    std::function<void(const std::string& key, double value)> apply;  // a setting changed (live preview / commit)

private:
    void Log(const std::string& s) { if (log) log(s); }
    void Def(const As2Value& on, const std::string& name, As2Native fn);
    void SetValue(const std::string& key, double v);
    void LoadValues();  // settingData.value <- the saved settings
    As2Vm& vm_;
    SgfxPlayer& player_;
    SaveProfile& save_;
    As2Value settingData_, value_;
    As2Value saveCallback_;
    bool savePending_ = false;
};

}  // namespace hw
