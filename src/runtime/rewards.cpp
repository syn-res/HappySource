#include "rewards.h"

#include <cstdio>
#include <fstream>
#include <sstream>

#include "json.h"

namespace hw {

namespace fs = std::filesystem;

RewardPolicy LoadRewardPolicy(const fs::path& overridePath, const fs::path& saveFile) {
    RewardPolicy p;
    fs::path file = overridePath;
    if (file.empty() && !saveFile.empty()) file = saveFile.parent_path() / "reward_policy.json";
    std::error_code ec;
    if (file.empty() || !fs::exists(file, ec)) return p;
    std::ifstream in(file, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    try {
        const Json j = Json::Parse(ss.str());
        if (j["enabled"].type() == Json::Type::Bool) p.enabled = j["enabled"].Bool();
        for (const auto& [k, v] : j["count"].Members()) p.count[k] = int(v.Number(0));
        p.level = std::max(1, int(j["level"].Number(1)));
        if (j["pool"].type() == Json::Type::Array) {
            p.pool.clear();
            for (const Json& e : j["pool"].Items()) p.pool.push_back(e.String());
        }
        p.source = file.string();
    } catch (const std::exception& e) {
        std::printf("reward: policy %s unreadable (%s); built-in default used\n", file.string().c_str(), e.what());
    }
    return p;
}

std::vector<RewardRecord> ApplyMatchRewards(SaveProfile& save, const Json& result, const RewardPolicy& policy,
                                            const Json& catalog, std::string* note) {
    auto skip = [&](const std::string& why) { if (note) *note = why; return std::vector<RewardRecord>{}; };
    const std::string match = result["matchId"].String();
    if (match.empty()) return skip("no match id (not a completed match result)");
    if (result["completed"].type() == Json::Type::Bool && !result["completed"].Bool()) return skip("match not completed");
    if (!policy.enabled) return skip("rewards disabled by policy");
    if (save.Claimed(match)) return skip("match " + match + " already rewarded");
    const std::string winner = result["winner"].String(), team = result["team"].String();
    const std::string outcome = winner == "draw" ? "draw" : winner == team ? "win" : "loss";
    const auto it = policy.count.find(outcome);
    const int n = it == policy.count.end() ? 0 : it->second;
    std::vector<RewardRecord> out;
    unsigned h = 2166136261u;  // FNV-1a of the match id
    for (char c : match) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    for (int k = 0; k < n && !policy.pool.empty(); ++k) {
        const std::string& id = policy.pool[(h + unsigned(k)) % policy.pool.size()];
        if (catalog[id].type() != Json::Type::Object) {
            std::printf("reward: pool item %s is not in ItemSeedParam; skipped\n", id.c_str());
            continue;
        }
        RewardRecord r{match, outcome, save.Add(id, policy.level), id, policy.level};
        save.rewards.push_back(r);
        out.push_back(r);
    }
    save.claimedMatches.push_back(match);
    if (note) *note = outcome + ", " + std::to_string(out.size()) + " item(s) by " + policy.source;
    return out;
}

}  // namespace hw
