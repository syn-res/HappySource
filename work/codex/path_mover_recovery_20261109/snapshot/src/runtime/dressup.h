// Dress-Up inventory screen: the original UI_Item_Equipment/Item_Equipment.sgfx bound to the offline save profile
// through the callbacks the native installs on the movie root (docs/DRESSUP_NATIVE_CONTRACT.md, recovered by Codex):
//   _root.fromApp = "WINDOWS"; getTabInfo(tabName) -> _root.addItemTab(tabName, tabData); equipItem(handle, part);
//   isEquipItem; iconUpdate; cursorIn; getFilter; sort; getItemNum; save -> machine.processEvent("completeSaved");
//   commit; rollbackModel; close; and the dialog / shop callbacks (unsupported offline: logged, no success).
// Offline mapping (ours, explicit): one loadout per class -> profileIndex 0, set 0; jobStyle is the movie's six-style
// index (warrior 0, berserker 1, cleric 2, engineer 3, mage 4, sylph 5); parts 0 head, 1 body, 2 rightHand (weapon),
// 3 leftHand (shield), 4 accessory (stored only). Not recovered: thumbnails / mannequin rendering, the weight formula
// behind isEquipItem (always true here), sort-mode orders (CBF710), commit/rollback policy beyond the candidate.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "as2.h"
#include "combat.h"
#include "json.h"
#include "save_profile.h"
#include "strings.h"

namespace hw {

class SgfxPlayer;

class DressUpInventory {
public:
    DressUpInventory(As2Vm& vm, SgfxPlayer& player, SaveProfile& save, std::filesystem::path dataDir, std::string cls);
    void Bind();   // fromApp + root callbacks: before the movie's first frame (tab clips request data on load)
    void Start();  // startup(isSave, isFirst, validSellMode) then setProfile(profileIndex, jobStyle, set)
    void Frame();  // deferred movie events (completeSaved)
    std::function<void(const std::string&)> log;
    std::function<void()> done;  // the movie closed: return to the flow
    // iconUpdate(cell, handle): show `modelId`'s thumbnail in display cell `cell` ("" = empty cell / no model).
    std::function<void(int cell, const std::string& modelId)> icon;
    // The 3D preview (the native draws it behind the movie; CBBC40 "requests native preview work"): the class in a
    // loadout, slot -> catalog item id. Sent on start, cursor moves (hovered item substituted), equip and rollback.
    std::function<void(const std::string& cls, const std::map<std::string, std::string>& equip)> preview;
    void ShowPreview(const std::map<std::string, std::string>& loadout);  // loadout: slot -> instance uid
    std::map<std::string, std::string> candidate;  // slot -> instance uid: the unsaved selection
    int JobStyle() const;
    static const char* SlotOfPart(int part);   // "head", "body", "weapon", "shield", "accessory"

private:
    void Def(const std::string& name, As2Native fn);
    void SendTab(int part);
    std::string ItemOf(const As2Value& handle) const;  // "" for unknown / stale handles
    // The status panel (_global.setInfomation(src, dst), block_067): six character values for a loadout and one
    // item's info object (name, rarity, weight, lv, lvMax, params, buffs), or undefined for an empty slot.
    std::vector<float> StatusOf(const std::map<std::string, std::string>& loadout) const;
    As2Value ItemInfo(const std::string& uid) const;
    std::string Text(const std::string& key) const;  // localized (English) text as UTF-8
    void Log(const std::string& s) { if (log) log(s); }

    As2Vm& vm_;
    SgfxPlayer& player_;
    SaveProfile& save_;
    std::filesystem::path dataDir_;
    std::string cls_;
    Json items_;
    StringTable strings_;
    CombatTables combat_;
    std::map<const As2Object*, std::string> handles_;  // value object -> owned instance uid (rebuilt with every tab)
    std::vector<As2Ref> handleRefs_;                    // keep the handle objects alive while the movie uses them
    int filter_ = 0;
    bool savedPending_ = false;
};

}  // namespace hw
