// Local save profile (offline model of the player's persistent data): owned item instances, the equipment loadout
// per class and the options. Stored as editable JSON (default %LOCALAPPDATA%\HappyWarsRebuild\profile.json, or
// --save-file). The original keeps this on the game service; this file is the offline stand-in, not a recovered
// format. A missing file starts from the game's own starting equipment (ItemSetting initialEquipment_).
//
// Version 2 (current) separates the catalog from what is owned, following the community service notes
// (docs/LAUNCHER_SERVER_REVIEW.md "owned-item identity": ID = catalog entry, UniqueID = owned instance, Level,
// EnhanceExperience, LimitBreakCount; ItemEquip sends instance IDs). Each owned copy is an instance with its own uid,
// so two copies of one sword can differ; loadouts name instance uids. Version 1 (catalog id -> level, loadouts by
// catalog id) is read and migrated: one instance per item, loadouts re-pointed at those instances; the first write of
// a migrated profile keeps the old file as <file>.v1.bak.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace hw {

class Json;

struct OwnedItem {
    std::string uid;  // "u<N>", unique within the profile, never reused
    std::string id;   // ItemSeedParam catalog id
    int level = 1;
    int exp = 0;         // enhancement experience (stored; enhancement not implemented yet)
    int limitBreak = 0;  // limit-break count (stored)
    std::vector<std::string> buffs;  // optional BuffSeedParam IDs on this owned instance
};

struct RewardRecord {  // one item granted by the local reward policy (rebuild policy; Revival awards are service-side)
    std::string match, outcome, uid, id;
    int level = 1;
};

struct SaveProfile {
    static constexpr int kVersion = 2;
    std::filesystem::path path;
    std::map<std::string, OwnedItem> items;                              // uid -> owned instance
    std::map<std::string, std::map<std::string, std::string>> loadouts;  // class -> slot -> instance uid
    int nextUid = 1;
    int loadedVersion = 0;  // version read from the file (0: new profile)
    // Match results already rewarded (match ids from Game::ResultJson), so a result pays out once: repeat visits to
    // the result screen and restarts grant nothing more. Optional keys; older builds ignore them.
    std::vector<std::string> claimedMatches;
    std::vector<RewardRecord> rewards;
    bool Claimed(const std::string& match) const;
    // Options (UI_option settingData.value): cameraReverse, BGMVolume, SEVolume, voiceVolume, bright, hud. Defaults
    // are the movie's own authoring values (volumes 10, bright 32, camera 0); hud 0 is ASSUMED.
    std::map<std::string, double> settings = {{"cameraReverse", 0}, {"BGMVolume", 10}, {"SEVolume", 10},
                                              {"voiceVolume", 10},  {"bright", 32},    {"hud", 0}};

    static std::filesystem::path DefaultPath();
    // Reads `file` (version 1 or 2); when it does not exist, seeds one instance of every initialEquipment_ item.
    // False on a parse error or a newer version (the profile is then left empty and not overwritten).
    bool Load(const std::filesystem::path& file, const std::filesystem::path& dataDir);
    bool Save() const;

    std::string Add(const std::string& id, int level = 1);  // a new owned instance; returns its uid
    const OwnedItem* Find(const std::string& uid) const;    // nullptr for unknown / stale uids
    // A uid, or a catalog id resolved to an owned copy (highest level, then oldest). "" when none is owned.
    std::string Resolve(const std::string& ref) const;
    std::vector<const OwnedItem*> Owned() const;  // in uid order
    // class -> slot -> catalog id for the match (instances that no longer exist are skipped).
    std::map<std::string, std::string> CatalogLoadout(const std::string& cls) const;
    // Equip the owned instance `ref` (uid or catalog id) into `slot` for `cls` after the game's own checks
    // (Game::EquipError, shipped models) and ownership; one instance fills at most one slot of a loadout. "" on
    // success; `uidOut` receives the instance.
    std::string Equip(const Json& catalog, const std::filesystem::path& dataDir, const std::string& cls,
                      const std::string& slot, const std::string& ref, std::string* uidOut = nullptr);
};

}  // namespace hw
