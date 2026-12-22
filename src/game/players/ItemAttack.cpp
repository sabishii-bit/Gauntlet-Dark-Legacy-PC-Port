#include "game/players/ItemAttack.h"

#include <cmath>

#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"

namespace gdl::game {
namespace {
f32 activePhase(f32 elapsed, f32 lifetime, f32 delay) {
    if (elapsed < delay || elapsed >= lifetime) {
        return 0;
    }
    // ProcessEffects divides the remaining lifetime by the post-delay window.
    const f32 activeTime = lifetime - delay;
    return activeTime <= 1.0f / 30 ? 1 : (lifetime - elapsed) / activeTime;
}
} // namespace

std::optional<ItemAttack> ItemAttack::select(const PowerupEffects& worn) {
    // PlayerMotion's forced-attack priority precedes its close-combat selector.
    constexpr f32 kBreathDot = 0.866f;
    if ((worn.special & (powerup::kSkorneHorns | powerup::kSkorneMask)) != 0) {
        const bool horns = (worn.special & powerup::kSkorneHorns) != 0;
        return ItemAttack{PlayerDeed::Breathe,
                          "BOSS_BREATHE",
                          horns ? "S_HORNS" : "S_MASK",
                          50,
                          20,
                          0,
                          kBreathDot,
                          33,
                          powerup::kSpecial,
                          horns ? powerup::kSkorneHorns : powerup::kSkorneMask,
                          true};
    }
    if ((worn.special & powerup::kLeftGauntlet) != 0) {
        return ItemAttack{.deed = PlayerDeed::FireLeft,
                          .tree = "BOSSG_ELEC",
                          .sound = "S_GAUNTLET1",
                          .flags = 2,
                          .chargeKind = powerup::kSpecial,
                          .chargeMask = powerup::kLeftGauntlet};
    }
    if ((worn.special & powerup::kRightGauntlet) != 0) {
        return ItemAttack{.deed = PlayerDeed::FireRight,
                          .tree = "BOSSG_ACID",
                          .sound = "S_GAUNTLET2",
                          .flags = 4,
                          .chargeKind = powerup::kSpecial,
                          .chargeMask = powerup::kRightGauntlet};
    }
    if ((worn.weapon & damage::kSuperShot) != 0) {
        return ItemAttack{.deed = PlayerDeed::SuperShot, .tree = "SUPERARROW", .sound = {}};
    }
    if ((worn.weapon & damage::kHammer) != 0) {
        return ItemAttack{PlayerDeed::Hammer,
                          "EXPRING",
                          "S_THUNDERHAMMER",
                          100,
                          35,
                          0.1f,
                          -1,
                          32,
                          powerup::kWeapon,
                          damage::kHammer,
                          false};
    }
    u32 element = 0;
    std::string_view tree;
    std::string_view sound;
    if ((worn.special & powerup::kFireBreath) != 0) {
        element = 1;
        tree = "FIREBREATHE";
        sound = "S_BREATHFIRE";
    } else if ((worn.special & powerup::kAcidBreath) != 0) {
        element = 4;
        tree = "ACIDBREATHE";
        sound = "S_BREATHGAS";
    } else if ((worn.special & powerup::kLightningBreath) != 0) {
        element = 2;
        tree = "ELECBREATHE";
        sound = "S_BREATHELEC";
    } else {
        return std::nullopt;
    }
    return ItemAttack{
        PlayerDeed::Breathe, tree, sound, 40, 20, 0, kBreathDot, 32 | element, powerup::kSpecial,
        powerup::kBreath,    true};
}

f32 ItemAttack::damageAt(f32 elapsed, f32 lifetime) const {
    const f32 phase = activePhase(elapsed, lifetime, delay);
    return phase > 0.33f ? damage * 1.5f * (phase - 0.33f) : 0;
}

bool ItemAttack::reaches(const Mat4& parent, const MissileTarget& target, f32 elapsed, f32 lifetime,
                         TargetKind kind) const {
    if (damageAt(elapsed, lifetime) <= 0) {
        return false;
    }
    const f32 phase = activePhase(elapsed, lifetime, delay);
    const f32 activeRadius = radius * (1.33f - phase);
    const bool swarm = kind == TargetKind::Swarm;
    const Vec3 point = swarm ? target.base : target.pointNear(Vec3{parent[3]});
    const Vec3 delta = point - Vec3{parent[3]};
    const f32 distance = portable::hypot(delta.x, delta.z);
    const f32 reach = activeRadius + (target.surface.empty() ? target.radius : 0.0f);
    if (!swarm && !target.surface.empty() && !target.touches(Vec3{parent[3]}, activeRadius)) {
        return false;
    }
    if (distance > reach || (!swarm && std::abs(delta.y) > activeRadius + target.height * 0.5f)) {
        return false;
    }
    if (minDot <= -1) {
        return true;
    }
    const Vec2 forward{parent[2].x, parent[2].z};
    const f32 length = glm::length(forward);
    const f32 dot = distance > 0 && length > 0
                        ? glm::dot(Vec2{delta.x, delta.z} / distance, forward / length)
                        : 0;
    return dot >= (distance < 0.3f * reach ? minDot * 0.85f : minDot);
}
} // namespace gdl::game
