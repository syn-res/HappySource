#include "save_profile.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#include "game.h"
#include "json.h"

namespace hw {

namespace fs = std::filesystem;

namespace {

int UidNumber(const std::string& uid) {  // "u12" -> 12; 0 when malformed
    if (uid.size() < 2 || uid[0] != 'u') return 0;
    for (size_t i = 1; i < uid.size(); ++i)
        if (uid[i] < '0' || uid[i] > '9') return 0;
    return std::atoi(uid.c_str() + 1);
}

std::string Quote(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        o += c;
    }
    return o + "\"";
}

}  // namespace

fs::path SaveProfile::DefaultPath() {
    const char* base = std::getenv("LOCALAPPDATA");
    return fs::path(base ? base : ".") / "HappyWarsRebuild" / "profile.json";
}

std::string SaveProfile::Add(const std::string& id, int level) {
    OwnedItem it;
    it.uid = "u" + std::to_string(nextUid++);
    it.id = id;
    it.level = level;
    items[it.uid] = it;
    return it.uid;
}

const OwnedItem* SaveProfile::Find(const std::string& uid) const {
    auto it = items.find(uid);
    return it != items.end() ? &it->second : nullptr;
}

std::vector<const OwnedItem*> SaveProfile::Owned() const {
    std::vector<const OwnedItem*> out;
    for (const auto& [uid, it] : items) out.push_back(&it);
    std::sort(out.begin(), out.end(),
              [](const OwnedItem* a, const OwnedItem* b) { return UidNumber(a->uid) < UidNumber(b->uid); });
    return out;
}

std::string SaveProfile::Resolve(const std::string& ref) const {
    if (Find(ref)) return ref;
    const OwnedItem* best = nullptr;
    for (const OwnedItem* it : Owned())
        if (it->id == ref && (!best || it->level > best->level)) best = it;
    return best ? best->uid : "";
}

std::map<std::string, std::string> SaveProfile::CatalogLoadout(const std::string& cls) const {
    std::map<std::string, std::string> out;
    if (auto l = loadouts.find(cls); l != loadouts.end())
        for (const auto& [slot, uid] : l->second)
            if (const OwnedItem* it = Find(uid)) out[slot] = it->id;
    return out;
}

bool SaveProfile::Load(const fs::path& file, const fs::path& dataDir) {
    path = file;
    items.clear();
    loadouts.clear();
    nextUid = 1;
    loadedVersion = 0;
    std::FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) {  // first run: the game's starting equipment (all classes and sexes), one instance each
        const Json sets = LoadJson(dataDir / "json" / "item" / "ItemSetting.json")["JsonItemSetting"]["initialEquipment_"];
        std::vector<std::string> seen;
        for (const auto& [name, set] : sets.Members())
            for (const char* slot : {"weapon", "shield", "head", "body", "nudeWeapon", "nudeShield"}) {
                const std::string& id = set[slot].String();
                if (!id.empty() && std::find(seen.begin(), seen.end(), id) == seen.end()) seen.push_back(id);
            }
        std::sort(seen.begin(), seen.end());
        for (const std::string& id : seen) Add(id);
        return true;
    }
    std::string text;
    char buf[4096];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    std::fclose(f);
    try {
        const Json j = Json::Parse(text);
        loadedVersion = int(j["version"].Number(1));
        if (loadedVersion > kVersion)
            throw std::runtime_error("version " + std::to_string(loadedVersion) + " is newer than this build (" +
                                     std::to_string(kVersion) + ")");
        if (loadedVersion >= 2) {
            for (const Json& e : j["items"].Items()) {
                OwnedItem it;
                it.uid = e["uid"].String(), it.id = e["id"].String();
                it.level = int(e["level"].Number(1)), it.exp = int(e["exp"].Number(0));
                it.limitBreak = int(e["limitBreak"].Number(0));
                for (const Json& buff : e["buffs"].Items())
                    if (!buff.String().empty()) it.buffs.push_back(buff.String());
                if (!UidNumber(it.uid) || it.id.empty()) throw std::runtime_error("bad item entry '" + it.uid + "'");
                if (items.count(it.uid)) throw std::runtime_error("duplicate uid " + it.uid);
                items[it.uid] = it;
                nextUid = std::max(nextUid, UidNumber(it.uid) + 1);
            }
            nextUid = std::max(nextUid, int(j["nextUid"].Number(1)));  // never reuse the uid of a removed item
            for (const auto& [cls, slots] : j["loadouts"].Members())
                for (const auto& [slot, uid] : slots.Members()) {
                    if (Find(uid.String())) loadouts[cls][slot] = uid.String();
                    else std::printf("save: %s %s names missing instance %s; slot cleared\n", cls.c_str(), slot.c_str(),
                                     uid.String().c_str());
                }
        } else {  // version 1: catalog id -> level; loadouts by catalog id
            for (const auto& [id, lv] : j["inventory"].Members()) Add(id, int(lv.Number(1)));
            int slots = 0;
            for (const auto& [cls, s] : j["loadouts"].Members())
                for (const auto& [slot, id] : s.Members()) {
                    const std::string uid = Resolve(id.String());
                    if (!uid.empty()) loadouts[cls][slot] = uid, ++slots;
                    else std::printf("save: v1 %s %s=%s is not owned; slot cleared\n", cls.c_str(), slot.c_str(),
                                     id.String().c_str());
                }
            std::printf("save: migrated v1 profile: %zu items -> instances, %d loadout slots kept\n", items.size(), slots);
        }
        for (const auto& [key, v] : j["settings"].Members())
            if (v.type() == Json::Type::Number) settings[key] = v.Number();
        for (const Json& m : j["claimedMatches"].Items()) claimedMatches.push_back(m.String());
        for (const Json& r : j["rewards"].Items())
            rewards.push_back({r["match"].String(), r["outcome"].String(), r["uid"].String(), r["id"].String(),
                               int(r["level"].Number(1))});
    } catch (const std::exception& e) {
        std::printf("save: cannot read %s: %s\n", file.string().c_str(), e.what());
        items.clear(), loadouts.clear();
        path.clear();  // never overwrite a file that could not be read
        return false;
    }
    return true;
}

bool SaveProfile::Claimed(const std::string& match) const {
    for (const auto& m : claimedMatches)
        if (m == match) return true;
    return false;
}

bool SaveProfile::Save() const {
    if (path.empty()) return false;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (loadedVersion == 1) {  // keep the pre-migration file once
        const fs::path bak = path.string() + ".v1.bak";
        if (!fs::exists(bak, ec)) fs::copy_file(path, bak, ec);
    }
    std::string out = "{\n  \"version\": " + std::to_string(kVersion) + ",\n  \"nextUid\": " + std::to_string(nextUid) +
                      ",\n  \"items\": [";
    bool first = true;
    for (const OwnedItem* it : Owned()) {
        out += first ? "\n    " : ",\n    ";
        out += "{\"uid\": " + Quote(it->uid) + ", \"id\": " + Quote(it->id) + ", \"level\": " + std::to_string(it->level) +
               ", \"exp\": " + std::to_string(it->exp) + ", \"limitBreak\": " + std::to_string(it->limitBreak);
        if (!it->buffs.empty()) {
            out += ", \"buffs\": [";
            for (size_t i = 0; i < it->buffs.size(); ++i) {
                if (i) out += ", ";
                out += Quote(it->buffs[i]);
            }
            out += "]";
        }
        out += "}";
        first = false;
    }
    out += "\n  ],\n  \"loadouts\": {";
    first = true;
    for (const auto& [cls, slots] : loadouts) {
        out += (first ? "\n    " : ",\n    ") + Quote(cls) + ": {";
        bool f2 = true;
        for (const auto& [slot, uid] : slots) {
            out += (f2 ? "" : ", ") + Quote(slot) + ": " + Quote(uid);
            f2 = false;
        }
        out += "}";
        first = false;
    }
    out += "\n  },\n  \"settings\": {";
    first = true;
    for (const auto& [key, v] : settings) {
        char num[32];
        std::snprintf(num, sizeof(num), "%g", v);
        out += (first ? "\n    " : ",\n    ") + Quote(key) + ": " + num;
        first = false;
    }
    out += "\n  },\n  \"claimedMatches\": [";
    first = true;
    for (const auto& m : claimedMatches) out += (first ? "" : ", ") + Quote(m), first = false;
    out += "],\n  \"rewards\": [";
    first = true;
    for (const auto& r : rewards) {
        out += (first ? "\n    " : ",\n    ") + std::string("{\"match\": ") + Quote(r.match) + ", \"outcome\": " +
               Quote(r.outcome) + ", \"uid\": " + Quote(r.uid) + ", \"id\": " + Quote(r.id) +
               ", \"level\": " + std::to_string(r.level) + "}";
        first = false;
    }
    out += "\n  ]\n}\n";
    const fs::path tmp = path.string() + ".tmp";  // write then replace, so a crash keeps the old file
    std::FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    if (!ok) return false;
    fs::rename(tmp, path, ec);
    return !ec;
}

std::string SaveProfile::Equip(const Json& catalog, const fs::path& dataDir, const std::string& cls,
                               const std::string& slot, const std::string& ref, std::string* uidOut) {
    const std::string uid = Resolve(ref);
    const OwnedItem* it = Find(uid);
    if (!it) return UidNumber(ref) ? "no such owned instance (stale handle)" : "not owned (inventory)";
    std::string why = Game::EquipError(catalog, cls, slot, it->id, "");
    if (why.empty()) why = Game::ItemModelsError(dataDir, catalog[it->id]);
    if (!why.empty()) return why;
    for (const auto& [other, u] : loadouts[cls])
        if (u == uid && other != slot) return "instance " + uid + " is already equipped as " + other;
    loadouts[cls][slot] = uid;
    if (uidOut) *uidOut = uid;
    return "";
}

}  // namespace hw
