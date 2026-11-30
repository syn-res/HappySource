#include "dressup.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "game.h"
#include "sgfx_player.h"

namespace hw {

namespace {

// Tab names by partIndex: pointer table at 0x1693BAC (head, body, rightHand, leftHand, accessory).
const char* const kTabs[] = {"head", "body", "rightHand", "leftHand", "accessory"};

// Category table 0x13F4858 (DD6410(jobStyle, partIndex)): every style 0,1,2,3,4 except the berserker's left hand (2).
int Category(int jobStyle, int part) { return jobStyle == 1 && part == 3 ? 2 : part; }

}  // namespace

const char* DressUpInventory::SlotOfPart(int part) {
    static const char* const kSlots[] = {"head", "body", "weapon", "shield", "accessory"};
    return part >= 0 && part < 5 ? kSlots[part] : "";
}

DressUpInventory::DressUpInventory(As2Vm& vm, SgfxPlayer& player, SaveProfile& save, std::filesystem::path dataDir,
                                   std::string cls)
    : vm_(vm), player_(player), save_(save), dataDir_(std::move(dataDir)), cls_(std::move(cls)) {
    items_ = LoadJson(dataDir_ / "json" / "item" / "ItemSeedParam.json")["JsonItemParam"]["itemSeedParam_"];
    if (auto it = save_.loadouts.find(cls_); it != save_.loadouts.end()) candidate = it->second;
}

int DressUpInventory::JobStyle() const {  // the movie's style definitions (block_063 8593..9078)
    static const char* const kStyles[] = {"warrior", "berserker", "cleric", "engineer", "mage", "sylph"};
    for (int i = 0; i < 6; ++i)
        if (cls_ == kStyles[i]) return i;
    return 0;
}

void DressUpInventory::Def(const std::string& name, As2Native fn) {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    vm_.Set(root, name, As2Value::Obj(vm_.NewNative(std::move(fn))));
}

std::string DressUpInventory::ItemOf(const As2Value& handle) const {
    if (!handle.IsObject()) return "";
    auto it = handles_.find(handle.o.get());
    return it != handles_.end() ? it->second : "";
}

// getTabInfo -> addItemTab(tabName, tabData) with tabData { partIndex, elements, profileIndex, set, category,
// jobStyle } (0xCBD4E0 member order). elements: max(5, ceil(N/5)) rows of exactly five, unused cells the pool's
// shared nullElement. Each element from elementPool.acquire(): isNew, rare (seed Rare), value (our handle object),
// reserve.equip {profileIndex, set, partIndex}, equip = that tuple when in the loadout, else undefined.
void DressUpInventory::SendTab(int part) {
    const std::string slot = SlotOfPart(part);
    std::vector<std::string> list;  // owned instance uids: every copy is its own cell
    auto catalogOf = [&](const std::string& uid) -> std::string {
        const OwnedItem* o = save_.Find(uid);
        return o ? o->id : "";
    };
    for (const OwnedItem* owned : save_.Owned()) {
        const std::string& id = owned->id;
        const Json& it = items_[id];
        if (it.type() != Json::Type::Object) continue;
        if (part == 4) {  // accessory tab: ACC_* items equipable by the class (stored, not attached in matches)
            const std::string type = it["ItemType"].String();
            const std::string base = cls_ == "berserker" || cls_ == "warrior" ? "Warrior"
                                   : cls_ == "engineer" || cls_ == "cleric" ? "Cleric" : "Mage";
            if (type.rfind("ACC_", 0) == 0 && it[base + "Equip"].Bool()) list.push_back(owned->uid);
            continue;
        }
        if (Game::EquipError(items_, cls_, slot, id, "").empty() && Game::ItemModelsError(dataDir_, it).empty())
            list.push_back(owned->uid);
    }
    // Sort modes (getFilter / sort, 0..3) order the list natively in CBF710 (not recovered): SortNumber for all.
    std::stable_sort(list.begin(), list.end(), [&](const std::string& a, const std::string& b) {
        return items_[catalogOf(a)]["SortNumber"].Number() < items_[catalogOf(b)]["SortNumber"].Number();
    });
    const As2Value global = As2Value::Obj(vm_.global());
    const As2Value pool = vm_.Get(vm_.Get(vm_.Get(vm_.Get(global, "Gemini"), "Inventory"), "ItemTab"), "elementPool");
    if (!pool.IsObject()) {
        Log("dressup: Gemini.Inventory.ItemTab.elementPool missing; tab " + std::string(kTabs[part]) + " not sent");
        return;
    }
    const As2Value nullElement = vm_.Get(pool, "nullElement");
    auto tuple = [&]() {
        As2Ref t = vm_.NewObject();
        t->props["profileIndex"] = As2Value::Num(0), t->props["set"] = As2Value::Num(0);
        t->props["partIndex"] = As2Value::Num(part);
        return As2Value::Obj(t);
    };
    const int rows = std::max(5, int(list.size() + 4) / 5);
    std::vector<As2Value> rowValues;
    for (int r = 0; r < rows; ++r) {
        std::vector<As2Value> cells;
        for (int c = 0; c < 5; ++c) {
            const size_t k = size_t(r * 5 + c);
            if (k >= list.size()) {
                cells.push_back(nullElement);
                continue;
            }
            const std::string& id = list[k];  // instance uid
            As2Value e = vm_.CallMethod(pool, "acquire", {});
            if (!e.IsObject()) e = As2Value::Obj(vm_.NewObject());
            As2Ref handle = vm_.NewObject();  // the value handle names an owned instance, not a catalog entry
            handle->props["uid"] = As2Value::Str(id);  // diagnostics only; the movie treats it as opaque
            handle->props["id"] = As2Value::Str(catalogOf(id));
            handles_[handle.get()] = id;
            handleRefs_.push_back(handle);
            vm_.Set(e, "isNew", As2Value::Bool(false));
            vm_.Set(e, "rare", As2Value::Num(items_[catalogOf(id)]["Rare"].Number(1)));
            vm_.Set(e, "value", As2Value::Obj(handle));
            As2Value reserve = vm_.Get(e, "reserve");
            if (!reserve.IsObject()) reserve = As2Value::Obj(vm_.NewObject()), vm_.Set(e, "reserve", reserve);
            vm_.Set(reserve, "equip", tuple());
            auto eq = candidate.find(slot);
            vm_.Set(e, "equip", eq != candidate.end() && eq->second == id ? tuple() : As2Value{});
            cells.push_back(e);
        }
        rowValues.push_back(As2Value::Obj(vm_.NewArray(cells)));
    }
    As2Ref tab = vm_.NewObject();
    tab->props["partIndex"] = As2Value::Num(part);
    tab->props["elements"] = As2Value::Obj(vm_.NewArray(rowValues));
    tab->props["profileIndex"] = As2Value::Num(0);
    tab->props["set"] = As2Value::Num(0);
    tab->props["category"] = As2Value::Num(Category(JobStyle(), part));
    tab->props["jobStyle"] = As2Value::Num(JobStyle());
    Log("dressup: tab " + std::string(kTabs[part]) + ": " + std::to_string(list.size()) + " items, " +
        std::to_string(rows) + " rows");
    vm_.CallMethod(As2Value::Obj(vm_.ClipObject(player_.Root())), "addItemTab",
                   {As2Value::Str(kTabs[part]), As2Value::Obj(tab)});
}

void DressUpInventory::Bind() {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    vm_.Set(root, "fromApp", As2Value::Str("WINDOWS"));  // 0xE301DC..0xE3021F
    // _global.slotMaxNum: inventory capacity, set by the native when fromApp is not "CS5" (block_063 10374: the movie
    // only sets 1024 itself in authoring mode). It sizes the element pool (ItemTab.reserve) and is the counter's max.
    // The native value is not recovered: the movie's own 1024 is used (ASSUMED).
    vm_.Set(As2Value::Obj(vm_.global()), "slotMaxNum", As2Value::Num(1024));
    auto arg = [](const std::vector<As2Value>& a, size_t i) { return i < a.size() ? a[i] : As2Value{}; };
    Def("getTabInfo", [this, arg](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        const std::string name = vm.ToString(arg(a, 0));
        for (int p = 0; p < 5; ++p)
            if (name == kTabs[p]) SendTab(p);
        return As2Value{};
    });
    Def("equipItem", [this, arg](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        const std::string uid = ItemOf(arg(a, 0));
        const int part = int(vm.ToNumber(arg(a, 1)));
        const std::string slot = SlotOfPart(part);
        const OwnedItem* owned = save_.Find(uid);
        if (!owned || slot.empty()) {  // unknown handle, or its instance no longer owned
            Log("dressup: equipItem rejected: stale or unknown handle / part");
            return As2Value::Bool(false);
        }
        const std::string id = owned->id;
        for (const auto& [other, u] : candidate)
            if (u == uid && other != slot) {
                Log("dressup: equipItem " + slot + "=" + uid + " rejected: already equipped as " + other);
                return As2Value::Bool(false);
            }
        std::string why = part == 4 ? "" : Game::EquipError(items_, cls_, slot, id, "");
        if (why.empty()) why = Game::ItemModelsError(dataDir_, items_[id]);
        if (!why.empty()) {
            Log("dressup: equipItem " + slot + "=" + id + " rejected: " + why);
            return As2Value::Bool(false);
        }
        candidate[slot] = uid;
        Log("dressup: equipItem " + slot + "=" + id + " (" + items_[id]["Name"].String() + "), unsaved, instance " +
            uid + " level " + std::to_string(owned->level));
        SendTab(part);  // refresh the tab's equip marks (INFERRED: the native refreshes after its candidate edit)
        return As2Value::Bool(true);
    });
    Def("isEquipItem", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        return As2Value::Bool(true);  // weight check A55F80 <= controller+0x10: formula not recovered (ASSUMED ok)
    });
    Def("iconUpdate", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value{}; });  // thumbnails: not rendered
    Def("cursorIn", [this, arg](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        const OwnedItem* owned = save_.Find(ItemOf(arg(a, 1)));
        const std::string id = owned ? owned->id + " (" + owned->uid + ")" : "";
        if (!id.empty()) Log("dressup: cursor " + std::string(SlotOfPart(int(vm.ToNumber(arg(a, 0))))) + " " + id);
        return As2Value{};  // preview / status update (CBBC40): mannequin not rendered yet
    });
    Def("getFilter", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(filter_); });
    Def("sort", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        filter_ = (filter_ + 1) % 4;  // CB8EC0: modulo four, then the five tabs refresh
        for (int p = 0; p < 5; ++p) SendTab(p);
        return As2Value{};
    });
    Def("getItemNum", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        return As2Value::Num(double(save_.items.size()));  // owned instances (no pending-sale state offline)
    });
    Def("commit", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        Log("dressup: commit (candidate kept until save)");
        return As2Value{};
    });
    Def("rollbackModel", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        auto it = save_.loadouts.find(cls_);
        candidate = it != save_.loadouts.end() ? it->second : std::map<std::string, std::string>{};
        Log("dressup: rollback to the saved loadout");
        return As2Value{};
    });
    Def("save", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        auto previous = save_.loadouts[cls_];
        save_.loadouts[cls_] = candidate;
        if (!save_.Save()) {  // a failed write stays observable: no completeSaved, the old loadout is kept
            save_.loadouts[cls_] = previous;
            Log("dressup: save FAILED (" + save_.path.string() + "); completeSaved not sent");
            return As2Value{};
        }
        Log("dressup: saved " + save_.path.string());
        savedPending_ = true;  // completeSaved on the next tick, after the calling state settles (recommendation)
        return As2Value{};
    });
    Def("close", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        Log("dressup: close");
        if (done) done();
        return As2Value{};
    });
    // checkOrigin (CB9090): guardCheckOrigin on toExit; true = nothing changed -> ending (no save), false -> exit,
    // whose waitConfirm asks Yes/No. INFERRED meaning from the state table: the unsaved selection equals the save.
    Def("checkOrigin", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        auto it = save_.loadouts.find(cls_);
        const auto saved = it != save_.loadouts.end() ? it->second : std::map<std::string, std::string>{};
        return As2Value::Bool(candidate == saved);
    });
    Def("getHappyStar", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(0); });
    Def("getCharaStatusName", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Str(""); });
    // confirmLeaveInstant (CBB370) is deliberately not installed: when present the movie calls it instead of its own
    // Yes/No caution dialog ($TXCDI00001) on leaving with changes, and the native body is not recovered. Without it
    // the movie's dialog drives confirmYes / confirmNo itself (offline choice, documented).
    // Server / shop / dialog operations: not available offline. Logged; nothing reports success.
    for (const char* name : {"openRovDialog", "openDeleteDialog", "openRobSelfDialog", "openStartDialog", "changeColor",
                             "removeItem", "deleteItem", "disableEquip", "onFirst"})
        Def(name, [this, name](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
            Log(std::string("dressup: ") + name + " (not available offline)");
            return As2Value{};
        });
}

void DressUpInventory::Start() {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    // startup(isSave, isFirst, validSellMode): the native arguments are not recovered; saving on, first-visit off,
    // selling off (no shop offline). INFERRED from the movie's own CS5 call startup(true, false, true).
    vm_.CallMethod(root, "startup", {As2Value::Bool(true), As2Value::Bool(false), As2Value::Bool(false)});
    vm_.CallMethod(root, "setProfile", {As2Value::Num(0), As2Value::Num(JobStyle()), As2Value::Num(0)});
    // The root stops on frame 1 when fromApp is not "CS5" (block_064) and startup() does not play it; the opening
    // animation's last frame script (block_150) sends machine.processEvent("active"), opening -> edit, where input
    // is handled. So the host plays the root timeline here (INFERRED: the native start call is not recovered).
    vm_.CallMethod(root, "play", {});
    Log("dressup: started " + cls_ + " (jobStyle " + std::to_string(JobStyle()) + ", profileIndex 0, set 0)");
}

void DressUpInventory::Frame() {
    if (!savedPending_) return;
    savedPending_ = false;
    const As2Value machine = vm_.Get(As2Value::Obj(vm_.global()), "machine");
    if (machine.IsObject()) vm_.CallMethod(machine, "processEvent", {As2Value::Str("completeSaved")});
    Log("dressup: completeSaved");
}

}  // namespace hw
