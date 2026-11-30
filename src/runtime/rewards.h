// Local post-match rewards. REBUILD POLICY, not recovered behaviour: in Happy Wars Revival (and the original service)
// the client sends f:GameResult and takes reward amounts and items from the service reply JsonRadarResultGameResult
// (rewardHappyStar / rewardItem, bound at 888754 / 88877F; work/claude/extract_20261110/BLOCKERS.md item 9). The
// offline runtime has no service, so this module grants items by a configurable policy:
//   - policy file: --reward-policy FILE, else reward_policy.json next to the save, else the built-in default below;
//   - JSON: {"enabled": true, "count": {"win": 1, "draw": 1, "loss": 1}, "level": 1, "pool": ["ITEM_...", ...]};
//   - the item is picked from the pool by a hash of the match id (deterministic: the same match always picks the same
//     item, so a re-run proves idempotence rather than luck);
//   - each completed match id pays out once (SaveProfile::claimedMatches); a match without a result file (quit /
//     cancelled) has nothing to claim.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "save_profile.h"

namespace hw {

class Json;

struct RewardPolicy {
    bool enabled = true;
    std::map<std::string, int> count = {{"win", 1}, {"draw", 1}, {"loss", 1}};
    int level = 1;
    std::vector<std::string> pool = {"ITEM_WEPON_0070", "ITEM_HEAD_0170"};  // shipped, equippable, models present
    std::string source = "built-in default";
};

RewardPolicy LoadRewardPolicy(const std::filesystem::path& overridePath, const std::filesystem::path& saveFile);

// Applies the policy for one match result (Game::ResultJson). Returns the granted rewards (empty when already claimed,
// disabled or not a completed match). `note` explains a skip. The caller saves the profile.
std::vector<RewardRecord> ApplyMatchRewards(SaveProfile& save, const Json& result, const RewardPolicy& policy,
                                            const Json& catalog, std::string* note);

}  // namespace hw
