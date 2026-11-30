#include "combat.h"

#include <algorithm>
#include <stdexcept>

#include "json.h"

namespace hw {

float CombatTables::Grid::At(float row, float col) const {
    auto locate = [](const float* axis, float x, int& i, float& t) {
        x = std::clamp(x, axis[0], axis[4]);
        i = 0;
        while (i < 3 && x > axis[i + 1]) ++i;
        const float span = axis[i + 1] - axis[i];
        t = span > 0 ? (x - axis[i]) / span : 0;
    };
    int r, c;
    float tr, tc;
    locate(rows, row, r, tr);
    locate(cols, col, c, tc);
    const float a = v[r][c] + (v[r][c + 1] - v[r][c]) * tc;
    const float b = v[r + 1][c] + (v[r + 1][c + 1] - v[r + 1][c]) * tc;
    return a + (b - a) * tr;
}

void CombatTables::Load(const std::filesystem::path& dataDir) {
    dataDir_ = dataDir;
    const Json d = LoadJson(dataDir / "json" / "player" / "PlayerDamageParam.json")["JsonPlayerParam"]["damageParam_"]["data"];
    // DamagePower_<r><c>: r follows DamageDefenseLvl_r, c follows DamageAttackLvl_c (power rises with c and falls
    // with r in every row and column, so c is the attacker's level). GuardDamageCoef_<r><c>: r follows GuardLvl_r
    // (coefficient falls), c follows GuardBaseDamageLvl_c (rises). BlowPower like DamagePower.
    auto fill = [&](Grid& g, const char* rowKey, const char* colKey, const char* valueKey) {
        for (int i = 0; i < 5; ++i) {
            g.rows[i] = float(d[rowKey + std::to_string(i)].Number(-1));
            g.cols[i] = float(d[colKey + std::to_string(i)].Number(-1));
            for (int j = 0; j < 5; ++j) g.v[i][j] = float(d[valueKey + std::to_string(i) + std::to_string(j)].Number(-1));
        }
        if (g.rows[4] <= 0 || g.cols[4] <= 0) throw std::runtime_error(std::string("PlayerDamageParam: missing ") + valueKey);
    };
    fill(damage_, "DamageDefenseLvl_", "DamageAttackLvl_", "DamagePower_");
    fill(guard_, "GuardLvl_", "GuardBaseDamageLvl_", "GuardDamageCoef_");
    fill(blow_, "BlowDefenseLvl_", "BlowAttackLvl_", "BlowPower_");

    const Json basic = LoadJson(dataDir / "json" / "player" / "PlayerBasicParam.json")["JsonPlayerParam"]["basicParam_"]["normal"];
    backAttackCoef = float(basic["backAttackCoef_"].Number(backAttackCoef));

    const Json hp = LoadJson(dataDir / "json" / "player" / "PlayerHitParam.json")["JsonPlayerParam"]["hitParam_"];
    for (const auto& [name, h] : hp.Members()) {
        HitDef def;
        def.name = name;
        def.kind = h["kind_"].String();
        def.attribute = h["attribute_"].String();
        def.radius = float(h["radius_"].Number());
        def.damageRate = float(h["damageRate_"].Number(0));
        def.blowRate = float(h["blowRate_"].Number(0));
        def.blowRadius = float(h["blowRadius_"].Number(0));
        def.superBlowRadius = float(h["superBlowRadius_"].Number(0));
        def.superBlowRate = float(h["superBlowRate_"].Number(0));
        def.stumbleRadius = float(h["stumbleRadius_"].Number(0));
        def.stumbleRate = float(h["stumbleRate_"].Number(0));
        def.gimmickDamageRate = float(h["gimmickDamageRate_"].Number(def.damageRate));
        const auto& c = h["center_"].Items();
        if (c.size() == 3) def.center = {float(c[0].Number()), float(c[1].Number()), float(c[2].Number())};
        // JsonBulletParam (MagicShot projectiles): spawn offset from boneName_, initialRate_, livingTime_.
        def.bullet = h["@class"].String() == "JsonBulletParam";
        def.bone = h["boneName_"].String();
        const auto& t = h["trans_"].Items();
        if (t.size() == 3) def.trans = {float(t[0].Number()), float(t[1].Number()), float(t[2].Number())};
        def.speed = float(h["initialRate_"].Number(0));
        def.life = float(h["livingTime_"].Number(0));
        def.interval = float(h["interval_"].Number(0));
        def.fparam0 = float(h["fparam0_"].Number(0));
        hits_[name] = def;
    }
}

const HitDef* CombatTables::Hit(const std::string& name) const {
    auto it = hits_.find(name);
    return it == hits_.end() ? nullptr : &it->second;
}

ClassStats CombatTables::Stats(const std::string& jobKey, int level) const {
    // One object per class: warriorParam_, clericParam_, mageParam_, berserkerParam_, engineerParam_, sylphParam_.
    const Json all = LoadJson(dataDir_ / "json" / "player" / "PlayerJobParam.json")["JsonPlayerParam"];
    const Json& j = all[jobKey]["Lvl" + std::to_string(level)];
    if (!j.IsObject()) throw std::runtime_error("PlayerJobParam: no " + jobKey + " Lvl" + std::to_string(level));
    ClassStats s;
    s.hpMax = float(j["HpMax"].Number(s.hpMax));
    s.damageAttack = float(j["DamageAttackLvl"].Number(s.damageAttack));
    s.damageDefense = float(j["DamageDefenseLvl"].Number(s.damageDefense));
    s.guard = float(j["GuardLvl"].Number(s.guard));
    s.blowAttack = float(j["BlowAttackLvl"].Number(s.blowAttack));
    s.blowDefense = float(j["BlowDefenseLvl"].Number(s.blowDefense));
    s.hpRecover = float(j["HpRecoverSpeed"].Number(s.hpRecover));
    s.moveSpeed = float(j["MoveSpeed"].Number(s.moveSpeed));
    s.constructSpeed = float(j["ConstructSpeed"].Number(s.constructSpeed));
    s.gimmickAttack = float(j["GimmickAttackLvl"].Number(s.gimmickAttack));
    s.castleDamageRate = float(j["CastleDamageRate"].Number(s.castleDamageRate));
    s.magicAttack = float(j["MagicDamageAttackLvl"].Number(s.magicAttack));
    s.magicDefense = float(j["MagicDamageDefenseLvl"].Number(s.magicDefense));
    s.guardMagic = float(j["GuardMagicLvl"].Number(s.guardMagic));
    s.apMax = float(j["ApMax"].Number(s.apMax));
    s.apRecover = float(j["ApRecoverSpeed"].Number(s.apRecover));
    s.hpBoost = float(j["HpBoostRecoverSpeed"].Number(0));
    s.hpBoostStart = float(j["HpBoostRecoverStartSec"].Number(0));
    s.apBoost = float(j["ApBoostRecoverSpeed"].Number(0));
    s.apBoostStart = float(j["ApBoostRecoverStartSec"].Number(0));
    return s;
}

float CombatTables::DamagePower(float attackLvl, float defenseLvl) const { return damage_.At(defenseLvl, attackLvl); }
float CombatTables::GuardCoef(float guardLvl, float baseDamage) const { return guard_.At(guardLvl, baseDamage); }
float CombatTables::BlowPower(float attackLvl, float defenseLvl) const { return blow_.At(defenseLvl, attackLvl); }

}  // namespace hw
