#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/math/ApproximateLength.h"
#include "engine/math/PortableMath.h"

#include "game/combat/DamageTypes.h"
#include "game/combat/EffectFlags.h"
#include "game/critters/Combatant.h"
#include "game/critters/CombatantProjectile.h"

namespace gdl::game {

bool Combatant::supportsArea(const AttackDefinition& damage, const CombatEffectDefinition* sound) {
    constexpr u32 kAttachedAppearanceFlags = effect_flags::kBodyParent | effect_flags::kShakes |
                                             4U | effect_flags::kOnFloor | effect_flags::kDetached |
                                             effect_flags::kRootParent;
    // Root attachment takes precedence over the initial-root placement.
    // Garm's invisible damage carrier moves; its visible arc is separately
    // animated. Do not turn that unsupported carrier into an instant full hit.
    const u32 allowed = kAttachedAppearanceFlags |
                        (sound != nullptr && sound->follows() ? effect_flags::kAtInitialRoot : 0U);
    return sound != nullptr && (sound->flags & ~allowed) == 0 &&
           ((sound->flags & effect_flags::kDetached) == 0 || !sound->follows()) &&
           (damage.behaviorFlags & ~0x2000U) == 0 && damage.gravity == 0 &&
           (damage.speed == 0 || sound->tree == "NULLFX") && damage.morph < 0 &&
           damage.morphEnd < 0 && sound->link < 0;
}

std::optional<f32> Combatant::startArea(Actor& critter, s32 id, const AttackDefinition& damage,
                                        std::string_view node, std::optional<Mat4> worldParent,
                                        const std::optional<Mat4>& moveFrame) {
    const CombatEffectDefinition* sound = critter.definition->sound(damage.sound);
    if (sound == nullptr) {
        return std::nullopt;
    }
    // The effect starts, holding its wait (CritterDoTexmodNode), whether or not the area below
    // is one this port can stand up.
    holdOwnEffect();
    // Other policies need a world-space/moving effect owner, not a guessed root.
    if (!supportsArea(damage, sound)) {
        log::warn("critter {}: unsupported attached area policy for {}", critter.definition->name(),
                  sound->tree);
        return std::nullopt;
    }
    f32 life = sound->life;
    if (life <= 0) {
        // NULLFX has a zero-frame sequence at rate 30. Zero-frame effects use
        // thirty frames, not a zero-length hit or a missing visual's lifetime.
        life = 1.0f;
        if (sound->tree != "NULLFX") {
            const auto tree = critter.stock->effectLifetimes.find(sound->tree);
            if (tree == critter.stock->effectLifetimes.end()) {
                log::warn("critter {}: no area effect tree {}", critter.definition->name(),
                          sound->tree);
                return std::nullopt;
            }
            life = tree->second;
        }
    }
    // CritterDoTexmodNode and CritterDoSfx shrink the offsets with the drawn body once, as the
    // effect starts (0x8003D10C-0x8003D154, 0x8003D8A8-0x8003D8D4); the node stays whole.
    const f32 shrink = drawnShrink(critter);
    // Root-parent SFXX policies replace the supplied DAMG position outright.
    // World-mode damage rotates its offset before reparenting to the stage node.
    const bool rootParent = sound->follows();
    Vec3 offset = rootParent ? sound->offset : damage.offset + sound->offset;
    if (worldParent.has_value()) {
        offset = damageOffset(critter, damage.offset) + sound->offset * drawnScale(critter);
    }
    // CritterDoSfx lays an effect out where obj_d0 stands as CritterActivate starts it, before
    // CritterLookAtPlayer turns the look nodes (critter.c 2380-2395, 2576-2578).
    const Mat4 laidFrom = moveFrame.has_value() ? *moveFrame : moveNodeTransform(critter, node);
    if ((sound->flags & effect_flags::kDetached) != 0 && !worldParent.has_value()) {
        // Detached damage effects snapshot the hit node's world position. The
        // slam's hand can lift again without dragging the ground wave with it.
        const Vec3 position =
            Vec3{laidFrom * Vec4{sound->offset * shrink, 1}} + damageOffset(critter, damage.offset);
        // SfxSetMat copies the body's orientation, not the animated hand's.
        worldParent =
            portable::rotate(glm::translate(Mat4{1}, position), critter.yaw, Vec3{0, 1, 0});
        offset = Vec3{0};
    }
    if ((sound->flags & effect_flags::kOnFloor) != 0 && damage.hitSound < 0 &&
        m_sim.collision != nullptr) {
        const Mat4 parent =
            worldParent.value_or(rootParent ? simulationTransform(critter, node) : laidFrom);
        const Vec3 position{parent * Vec4{worldParent.has_value() ? offset : offset * shrink, 1}};
        const f32 radius = damage.radius * critter.scale;
        if (const auto floor =
                m_sim.collision->floorAt(position, 1 + radius * 0.5f, 5 + radius * 0.5f)) {
            Mat4 placement = glm::translate(Mat4{1}, Vec3{position.x, floor->y + 0.1f, position.z});
            placement = portable::rotate(
                placement, portable::atan2(floor->normal.z, floor->normal.y), Vec3{1, 0, 0});
            placement = portable::rotate(
                placement,
                -portable::atan2(floor->normal.x,
                                 portable::hypot(floor->normal.y, floor->normal.z)),
                Vec3{0, 0, 1});
            worldParent = placement;
            offset = Vec3{0};
        }
    }
    const Vec2 angles{damage.pitch, damage.yaw};
    CritterArea area;
    area.worldParent = worldParent;
    const auto& nodes = critter.stock->tree->nodes;
    if (!rootParent) {
        area.node = node;
    } else {
        const usize root = critter.branch.value_or(0);
        const s32 attachment = (sound->flags & effect_flags::kRootParent) != 0
                                   ? nodes[root].parent
                                   : static_cast<s32>(root);
        if (attachment >= 0) {
            area.node = nodes[static_cast<usize>(attachment)].name;
        }
    }
    const auto named = critter.stock->tree->findNode(node, kCombatantNodeNameLength);
    if (const auto ridden = moveNode(critter, node); !rootParent && !worldParent.has_value() &&
                                                     ridden.has_value() &&
                                                     (!named.has_value() || *named != *ridden)) {
        // CritterDoSfxSub hangs it, and its effect, from obj_d0 (critter.c 2287-2297), which for
        // a move naming no node is the root node it strikes from.
        area.node = nodes[*ridden].name;
    }
    if (damage.speed > 0) {
        CombatShot motion;
        motion.forward = Vec3{portable::sin(critter.yaw), 0, portable::cos(critter.yaw)};
        motion.rate = attackRate(critter);
        AttackDefinition physics = damage;
        // DAMG pitch/yaw rotate the area basis, not its non-projectile velocity.
        physics.pitch = physics.yaw = physics.yawSpread = 0;
        area.velocity = CombatantProjectile::velocity(physics, motion, 0);
    }
    const auto laidAt = [&](const Vec3& at) {
        const Mat4 local = CritterArea::placement(Mat4{1}, at, angles);
        // SfxSetPhysics applies launch yaw to the effect's local basis.
        return damage.speed > 0
                   ? portable::rotate(local, portable::atan2(area.velocity.x, area.velocity.z),
                                      Vec3{0, 1, 0})
                   : local;
    };
    // Measured at the whole node with its offset shrunk as it starts; its cue lies at that offset
    // on the drawn node, which the draw shrinks again (CritterDoSfxSub, pbTraverseDrawObjects).
    const Vec3 laid = worldParent.has_value() ? offset : offset * shrink;
    area.local = laidAt(laid);
    // It reaches as far as CritterDoTexmodNode sizes the effect, the drawn shrink included
    // (0x8003D410-0x8003D424).
    area.radius = damage.maxDistance * critter.scale * shrink;
    area.minDot = damage.minDot;
    area.damage = damage.damage * m_sim.scales.damage;
    area.flags = damage.flags;
    area.secondsLeft = life;
    area.lifetime = life;
    area.expanding = damage.type != AttackDefinition::kAttachedArea;
    const auto& rules = critter.definition->rules();
    if (rules.linearRadialAreas) {
        // Native effects grow their collision cylinder over the whole life,
        // retaining full damage. This is not GDL's fading directional wave.
        area.linearGrowth = true;
        area.minDot = -1;
        area.halfHeight = rules.areaHalfHeight;
    }
    critter.areas.push_back(area);

    CombatCue cue;
    cue.critter = id;
    cue.tree = sound->shows() ? sound->tree : std::string{};
    cue.sound = sound->soundFor(m_sim.realm);
    cue.soundPosition = Vec3{modelTransform(critter)[3]};
    const Mat4 parent = worldParent.value_or(attachmentTransform(critter, area.node));
    cue.position = Vec3{(parent * area.local)[3]};
    // Drawn at the body's drawn size (CritterDoSfxSub, 0x8003DE1C-0x8003DE4C), laid out in the
    // world or shrunk once more by the drawn node it rides.
    cue.scale = sound->scale * (worldParent.has_value() ? drawnScale(critter) : shrink);
    cue.life = life;
    cue.follows = !worldParent.has_value();
    cue.shakes = (sound->flags & effect_flags::kShakes) != 0;
    cue.rootAttachment = area.node.empty();
    if (!area.node.empty()) {
        cue.node = area.node;
    }
    cue.nodeOffset = laid;
    cue.pitchYaw = angles;
    cue.loop = false;
    if (worldParent.has_value()) {
        cue.placement = parent * area.local;
        cue.rootAttachment = false;
        cue.node.reset();
    }
    if (!cue.tree.empty() || !cue.sound.empty() || cue.shakes) {
        m_sim.cues.push_back(cue);
    }
    return life;
}

void Combatant::eruptArena(Actor& critter, s32 id, const AttackDefinition& damage,
                           std::span<const EnemyView> players) {
    const EnemyView* player = viewOf(players, critter.moveTarget);
    const CombatArenaTarget* nearest = nullptr;
    f32 best = 1.0e21f;
    const auto count = static_cast<s32>(critter.arenaTargets.size());
    s32 selected = -1;
    for (s32 i = 0; i < count; ++i) {
        const auto& target = critter.arenaTargets[static_cast<usize>(i)];
        if (target.active) {
            continue;
        }
        if (player == nullptr) {
            // SafeRockNearestTarget (0x80035c04..c34) checks entry i but returns
            // the rotated index. Preserve that asymmetry: the returned rock can
            // already be active. Do not silently turn it into a corrected search.
            selected = (critter.lastArenaTarget + i + 1) % count;
            break;
        }
        const f32 distance = approximateFlatLength(Vec3{target.placement[3]} - player->position);
        if (distance < best) {
            selected = i;
            best = distance;
        }
    }
    critter.lastArenaTarget = selected;
    if (selected < 0) {
        return;
    }
    nearest = &critter.arenaTargets[static_cast<usize>(selected)];
    if (const auto life = startArea(critter, id, damage, {}, nearest->placement)) {
        // The stage becomes solid one 30 Hz effect tick before its carrier expires.
        constexpr f32 kEffectTick = 1.0f / 30.0f;
        m_sim.arenaActivations.push_back({nearest->index, *life - kEffectTick});
    }
}

void Combatant::updateAreas(Actor& critter, s32 id, std::span<const EnemyView> players) {
    for (const CritterArea& area : critter.areas) {
        // Measured where GetWorldMat places the node, the offset shrunk as it started; the cue
        // rides it as drawn.
        const Mat4 parent = area.worldParent.value_or(simulationTransform(critter, area.node));
        for (const EnemyView& player : players) {
            if (!area.touches(parent, player)) {
                continue;
            }
            CombatBlow blow;
            blow.player = player.player;
            blow.critter = id;
            blow.damage = dealt(area.currentDamage());
            blow.flags = area.flags;
            if (blow.damage < 5) {
                blow.flags = (blow.flags & ~damage::kKnocks) | damage::kNoHitEffect;
            }
            blow.origin = Vec3{area.transform(parent)[3]};
            const Vec3 away = player.position - blow.origin;
            const f32 distance = glm::length(Vec2{away.x, away.z});
            blow.direction = distance > 0 ? Vec3{away.x, 0, away.z} * (0.25f / distance) : Vec3{0};
            blow.area = true;
            blow.repeatGap = area.hitGap();
            m_sim.blows.push_back(blow);
        }
        if (!critter.definition->effectsStrikeSwarm()) {
            continue;
        }
        // Then ProcessEffects' enemy pass (sfx.c 3023-3089): each of the swarm the spread reaches
        // whose world wait is out (fxhittime[0], the critter's owner past the four players),
        // struck by no player for the spread's harm with its damage type, driven flat away.
        const Vec3 centre{area.transform(parent)[3]};
        for (const EnemyBody& body : m_swarm) {
            if (body.worldHeld || !area.meetsEnemy(parent, body.centre, body.radius)) {
                continue;
            }
            m_sim.tramples.push_back({body.id, area.currentDamage(), centre,
                                      approximateFlatUnit(body.centre - centre), area.flags,
                                      area.fade()});
        }
    }
}
} // namespace gdl::game
