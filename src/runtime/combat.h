// Damage rules from the original tables: PlayerHitParam (hit volumes), PlayerDamageParam (level grids) and
// PlayerJobParam (class levels). Interpretations and confidence: docs/FIDELITY_LEDGER.md "Combat".
#pragma once

#include <DirectXMath.h>

#include <filesystem>
#include <map>
#include <string>

namespace hw {

struct HitDef {
    std::string name, kind, attribute;
    float radius = 0, damageRate = 1, blowRate = 0, gimmickDamageRate = 1;
    // Reaction zones by distance from the hit centre (0 = none): superBlowRadius_/superBlowRate_,
    // blowRadius_ (with blowRate_), stumbleRadius_/stumbleRate_ (native reader fields +0xF0..+0x104).
    float blowRadius = 0, superBlowRadius = 0, superBlowRate = 0, stumbleRadius = 0, stumbleRate = 0;
    DirectX::XMFLOAT3 center = {};  // character space: x right, y up, z forward (cm)
    // JsonBulletParam (projectile) fields. INFERRED: initialRate_ is the speed in units/s (1125 x livingTime_ 3 s
    // = 3375, close to rangeDistance_ 3000); trans_ offsets the spawn from boneName_.
    bool bullet = false;
    std::string bone;
    DirectX::XMFLOAT3 trans = {};
    float speed = 0, life = 0;
    float interval = 0;  // interval_: re-hit period of a lingering hit (frames; INFERRED 30 per second)
    float fparam0 = 0;   // fparam0_ (H_Circuit_Damage: the fixed HP loss, RECOVERED 66ACD9 -> 667CE0)
};

struct ClassStats {  // PlayerJobParam <class>Param_ Lvl<n>
    float hpMax = 80, damageAttack = 100, damageDefense = 100, guard = 100, blowAttack = 100, blowDefense = 100;
    float hpRecover = 1.8f, moveSpeed = 8.5f, constructSpeed = 100;
    float gimmickAttack = 100, castleDamageRate = 0.1f;  // GimmickAttackLvl, CastleDamageRate
    float magicAttack = 100, magicDefense = 100, guardMagic = 100;  // MagicDamageAttack/DefenseLvl, GuardMagicLvl
    float apMax = 100, apRecover = 5;  // ApMax, ApRecoverSpeed (/s)
    // Hp/ApBoostRecoverSpeed (/s) after Hp/ApBoostRecoverStartSec (s); 0 = no boost
    float hpBoost = 0, hpBoostStart = 0, apBoost = 0, apBoostStart = 0;
};

class CombatTables {
public:
    void Load(const std::filesystem::path& dataDir);
    const HitDef* Hit(const std::string& name) const;
    ClassStats Stats(const std::string& jobKey, int level) const;  // jobKey e.g. "warriorParam_"
    // DamagePower grid: attack level (columns) against defence level (rows), bilinear between breakpoints.
    float DamagePower(float attackLvl, float defenseLvl) const;
    // GuardDamageCoef grid: guard level (rows) against the incoming damage (columns, GuardBaseDamage).
    float GuardCoef(float guardLvl, float baseDamage) const;
    float BlowPower(float attackLvl, float defenseLvl) const;
    float backAttackCoef = 2;  // PlayerBasicParam backAttackCoef_

private:
    struct Grid {
        float rows[5] = {}, cols[5] = {}, v[5][5] = {};
        float At(float row, float col) const;
    };
    Grid damage_, guard_, blow_;
    std::map<std::string, HitDef> hits_;
    std::filesystem::path dataDir_;
};

}  // namespace hw
