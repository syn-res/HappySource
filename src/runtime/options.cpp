#include "options.h"

#include <cstdio>

#include "sgfx_player.h"

namespace hw {

namespace {
const char* const kKeys[] = {"cameraReverse", "BGMVolume", "SEVolume", "voiceVolume", "bright", "hud"};
}

void OptionsScreen::Def(const As2Value& on, const std::string& name, As2Native fn) {
    vm_.Set(on, name, As2Value::Obj(vm_.NewNative(std::move(fn))));
}

void OptionsScreen::SetValue(const std::string& key, double v) {
    vm_.Set(value_, key, As2Value::Num(v));
    if (apply) apply(key, v);
}

void OptionsScreen::LoadValues() {
    for (const char* k : kKeys) {
        auto it = save_.settings.find(k);
        SetValue(k, it != save_.settings.end() ? it->second : 0);
    }
}

void OptionsScreen::Bind() {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    vm_.Set(root, "fromApp", As2Value::Str("WINDOWS"));
    // disableSaveButton: onMenuStartup hides "Save Game" (option_menu_button5) and moves Back up when it is set
    // (block_174). The PC original (Happy Clone, 2026-11-02 capture v2_options.png) shows Settings / How to Play /
    // Controls / Credits / Back only, so the native sets it on PC. The page reads it from a preloaded register that
    // is _global or _parent (not decoded): set on both (INFERRED).
    vm_.Set(root, "disableSaveButton", As2Value::Bool(true));
    vm_.Set(As2Value::Obj(vm_.global()), "disableSaveButton", As2Value::Bool(true));
    vm_.Set(root, "languageData", As2Value::Obj(vm_.NewObject()));
    settingData_ = As2Value::Obj(vm_.NewObject());
    value_ = As2Value::Obj(vm_.NewObject());
    vm_.Set(settingData_, "value", value_);
    // The movie's authoring defaults, used by setDefaultParams (reads defaultValue on the page / _global).
    As2Ref def = vm_.NewObject();
    for (const char* k : kKeys) def->props[k] = As2Value::Num(SaveProfile{}.settings.at(k));
    vm_.Set(As2Value::Obj(vm_.global()), "defaultValue", As2Value::Obj(def));
    vm_.Set(root, "settingData", settingData_);
    LoadValues();

    Def(settingData_, "initialize", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        LoadValues();
        return As2Value{};
    });
    Def(settingData_, "checkOrigin", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>&) {
        for (const char* k : kKeys)  // true = nothing changed since the last save
            if (vm.ToNumber(vm.Get(value_, k)) != save_.settings[k]) return As2Value::Bool(false);
        return As2Value::Bool(true);
    });
    Def(settingData_, "rollback", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        LoadValues();  // live previews go back to the saved values
        Log("options: rollback");
        return As2Value{};
    });
    // Settings' toMainWithSave calls _root.save(Delegate(page, saveComplete)) when !settingData.checkOrigin(); the
    // same function is also reachable as settingData.save.
    As2Native save = [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        const auto previous = save_.settings;
        for (const char* k : kKeys) save_.settings[k] = vm.ToNumber(vm.Get(value_, k));
        if (!save_.Save()) {
            save_.settings = previous;
            Log("options: save FAILED (" + save_.path.string() + ")");
            return As2Value::Bool(false);
        }
        Log("options: saved " + save_.path.string());
        saveCallback_ = a.empty() ? As2Value{} : a[0];
        savePending_ = true;  // the movie's saveComplete on the next tick
        return As2Value::Bool(true);
    };
    Def(settingData_, "save", save);
    Def(As2Value::Obj(vm_.ClipObject(player_.Root())), "save", save);
    // Control change handlers: the CLIK change event's target is the control; sliders carry `value`, steppers and
    // button bars `selectedIndex` (INFERRED from the page's own loading code, which sets those fields).
    struct Handler { const char* method; const char* key; const char* field; };
    static const Handler kHandlers[] = {{"setCameraReverse", "cameraReverse", "selectedIndex"},
                                        {"setBGMVolume", "BGMVolume", "value"},
                                        {"setSEVolume", "SEVolume", "value"},
                                        {"setVoiceVolume", "voiceVolume", "value"},
                                        {"setBright", "bright", "value"},
                                        {"setHud", "hud", "selectedIndex"}};
    for (const Handler& h : kHandlers)
        Def(settingData_, h.method, [this, h](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
            if (a.empty()) return As2Value{};
            As2Value target = vm.Get(a[0], "target");
            if (!target.IsObject()) target = a[0];
            const As2Value v = vm.Get(target, h.field);
            if (v.IsUndefined()) return As2Value{};
            SetValue(h.key, vm.ToNumber(v));
            Log(std::string("options: ") + h.key + " = " + vm.ToString(v) + " (unsaved)");
            return As2Value{};
        });
    // confirmLeave(captionId, onYes, onNo): called by name from the pages (e.g. Settings' Exit with
    // "SettingSaveCaution", toMainWithSave, toMainInstant); installed by the native, body not recovered. Offline:
    // unchanged settings leave at once (onNo); otherwise the movie's own Yes/No caution dialog
    // (Gemini.MultiDialog.showCautionDialog, as UI_Item_Equipment's waitConfirm uses it) chooses. The message for
    // "SettingSaveCaution" is TXCDI00021 "Exiting the Settings menu. Do you want to save your changes?" (INFERRED
    // from the text: the native caption table is not recovered; TXCDI00001 used before is "Saving...").
    Def(root, "confirmLeave", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        const As2Value onYes = a.size() > 1 ? a[1] : As2Value{}, onNo = a.size() > 2 ? a[2] : As2Value{};
        const As2Value same = vm.CallMethod(settingData_, "checkOrigin", {});
        if (vm.ToBool(same)) {
            Log("options: confirmLeave: unchanged");
            if (onNo.IsObject()) vm.Call(onNo, As2Value{}, {});
            return As2Value{};
        }
        // Caption key -> message (RECOVERED, docs/PATH_MOVER_NATIVE_RECOVERY_2026-11-09.md, UI_common.json descriptors):
        // SettingSaveCaution -> $TXCDI00021 (Settings' Exit: yes = toMainWithSave, no = toMainInstant),
        // SettingKeepCaution -> $TXCDI00022 (the pause / other exits: yes = toMainNoop, no = toMainInstant). Both
        // descriptors are YESNO_NO / SE_SYS_NORMAL_DIALOG / PAUSE_SCENE; the default focus and the movie's caution
        // sound are kept as before (what YESNO_NO selects is not stated).
        const std::string key = a.empty() ? "" : vm.ToString(a[0]);
        const char* message = key == "SettingKeepCaution" ? "$TXCDI00022" : "$TXCDI00021";
        if (key != "SettingSaveCaution" && key != "SettingKeepCaution")
            Log("options: confirmLeave: unknown caption " + key + ", using $TXCDI00021");
        const As2Value md = vm.Get(vm.Get(As2Value::Obj(vm.global()), "Gemini"), "MultiDialog");
        const As2Value param = vm.CallMethod(md, "createButtonYesNoParam", {});
        if (param.IsObject()) vm.Set(param, "defaultFocus", As2Value::Num(0));
        const As2Value root = As2Value::Obj(vm.ClipObject(player_.Root()));
        const As2Value dlg = vm.CallMethod(md, "showCautionDialog",
                                           {root, As2Value::Str("Dialog"), param, As2Value::Str(message)});
        if (!dlg.IsObject()) {  // no dialog available: keep the user's changes rather than dropping them silently
            Log("options: confirmLeave: dialog unavailable, saving");
            if (onYes.IsObject()) vm.Call(onYes, As2Value{}, {});
            return As2Value{};
        }
        As2Ref listener = vm.NewObject();
        listener->props["callback"] = As2Value::Obj(vm.NewNative([this, onYes, onNo](As2Vm& vm2, const As2Value&,
                                                                                     const std::vector<As2Value>& e) {
            const std::string answer = e.empty() ? "" : vm2.ToString(vm2.Get(e[0], "data"));
            Log("options: confirmLeave: " + answer);
            const As2Value fn = answer == "yes" ? onYes : onNo;
            if (fn.IsObject()) vm2.Call(fn, As2Value{}, {});
            return As2Value{};
        }));
        vm.CallMethod(dlg, "addEventListener", {As2Value::Str("close"), As2Value::Obj(listener), As2Value::Str("callback")});
        Log("options: confirmLeave: dialog " + key + " " + message);
        return As2Value{};
    });
    Def(root, "close", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        Log("options: close");
        if (done) done();
        return As2Value{};
    });
}

// _global.startup(mode) resets every page, runs each page's handler for the mode (menu -> onMenuStartup, which wires
// the pages' buttons, e.g. Settings' Exit -> toMain -> confirmLeave) and starts the mode's first page. Main Menu ->
// Help & Options is mode "menu" (INFERRED; "pause" is the in-match variant, "setting" / "play" open one page).
void OptionsScreen::Start(const std::string& mode) {
    const As2Value g = As2Value::Obj(vm_.global());
    vm_.CallMethod(g, "startup", {As2Value::Str(mode)});
    Log("options: started (startup " + mode + ")");
}

void OptionsScreen::Frame() {
    if (!savePending_) return;
    savePending_ = false;
    if (saveCallback_.IsObject()) vm_.Call(saveCallback_, As2Value{}, {});
    Log("options: save complete");
}

}  // namespace hw
