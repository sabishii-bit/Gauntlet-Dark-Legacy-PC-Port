#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/core/Types.h"
#include "engine/math/ApproximateLength.h"
#include "engine/math/PortableMath.h"

#include "game/combat/EffectFlags.h"
#include "game/critters/Combatant.h"
#include "game/critters/CombatantBreath.h"
namespace gdl::game {
namespace {
constexpr f32 kNoFlatWay = 0.001f; ///< a flat length at or under which a way points nowhere

f32 flatDistance(const Vec3& a, const Vec3& b) {
    const f32 dx = a.x - b.x;
    const f32 dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

/** `way` laid flat at a unit's length, or `otherwise` when it has next to no flat length. */
Vec3 flatWayOr(const Vec3& way, const Vec3& otherwise) {
    const f32 length = std::sqrt(way.x * way.x + way.z * way.z);
    return length > kNoFlatWay ? Vec3{way.x / length, 0.0f, way.z / length} : otherwise;
}

/** `way` laid flat at a unit's length, or the way `yaw` faces when it has next to no flat
 * length. */
Vec3 flatWay(const Vec3& way, f32 yaw) {
    return flatWayOr(way, Vec3{portable::sin(yaw), 0.0f, portable::cos(yaw)});
}
} // namespace

void Combatant::strikeWith(Actor& critter, s32 id, const Mat4& moveFrame, s32 damageIndex,
                           std::span<const EnemyView> players, s32 swarmFrames) {
    const AttackDefinition* damage = critter.definition->damage(damageIndex);
    if (damage == nullptr || damage->damage <= 0.0f) {
        return;
    }
    Vec3 centre;
    f32 reach = 0.0f;
    std::optional<CombatantBreath> breath;
    // A ring or targeted area reaches as the effect CritterDoTexmodNode would start for it,
    // sized by the drawn shrink (0x8003D410-0x8003D424); a blow and a breath are measured whole.
    const f32 shrink = drawnShrink(critter);
    switch (damage->type) {
    case AttackDefinition::kBlow:
        // The offset turns with the move's node, unstretched by its scale key or the drawn
        // shrink; the player's cylinder grows by the reach alone (CritterNodePlayerCollide).
        centre = Vec3{moveFrame * Vec4{damage->offset, 1.0f}};
        reach = damage->maxDistance;
        break;
    case AttackDefinition::kRing:
        centre = critter.position;
        reach = damage->maxDistance * shrink;
        break;
    case AttackDefinition::kTargetArea:
        if (!critter.attackTarget.has_value()) {
            return;
        }
        centre = *critter.attackTarget + damageOffset(critter, damage->offset);
        reach = damage->maxDistance * shrink;
        break;
    case AttackDefinition::kBreath:
        // CritterFirePlayerCollide uses the move's node, not the actor's collision/attention
        // offset.
        breath = CombatantBreath::fromNode(moveFrame, *damage,
                                           critter.definition->rules().worldAxisBreathPitch);
        centre = breath->origin;
        break;
    default: return;
    }
    // A blow lands on each update its move tests it, held off by the player's hit gap; a ring
    // or a targeted area once a move.
    const bool gated = breath.has_value() || damage->type == AttackDefinition::kBlow;
    const bool tracksPressure = critter.definition->rules().pressureReferenceDamage > 0 &&
                                (breath.has_value() || damage->type == AttackDefinition::kBlow);
    // A blow pushes along its node's swing and away from the body's origin
    // (CritterNodePlayerCollide); the rest push straight out from where it stands.
    const bool swingPush = damage->type == AttackDefinition::kBlow;
    const Vec3 bodyOrigin = swingPush ? targetingOrigin(critter) : Vec3{0.0f};
    for (const EnemyView& view : players) {
        if (view.hidden || (!view.damageable && !tracksPressure) ||
            (!gated && std::ranges::find(critter.struckThisMove, view.player) !=
                           critter.struckThisMove.end())) {
            continue;
        }
        const Vec3 feet = view.position;
        const Vec3 body = feet + Vec3{0.0f, 0.5f * view.height, 0.0f};
        bool within = false;
        if (breath.has_value()) {
            const Vec3 contactCentre =
                feet + Vec3{0, view.collisionHeight.value_or(0.5f * view.height), 0};
            within = breath->touches(*damage, contactCentre, view.width(), 0.5f * view.height);
        } else if (damage->type == AttackDefinition::kBlow) {
            // CritterNodePlayerCollide expands Player.effectpos/col_radius/col_height,
            // not the smaller footprint used to keep the player off walls, and meets it through
            // LineCylinderCollide (0x80036570), by the fast length across.
            const f32 playerRadius = view.width();
            const f32 playerCentre = feet.y + view.collisionHeight.value_or(0.5f * view.height);
            within = approximateFlatLength(centre - feet) <= reach + playerRadius &&
                     std::abs(centre.y - playerCentre) <= 0.5f * view.height + reach;
        } else {
            // A ring or targeted area reaches the player's whole width too (ProcessEffects).
            within = flatDistance(centre, feet) <= reach + view.width() &&
                     std::abs(centre.y - body.y) <= 0.5f * view.height + damage->radius * shrink;
        }
        if (!within) {
            continue;
        }
        if (tracksPressure) {
            // The source contact consumer records raw DAMG damage after calling
            // player damage, even when armor or immunity prevents health loss.
            // Projectile dispatch is a separate path and does not enter this ledger.
            m_sim.pressure.note(view.player, damage->damage);
        }
        if (!view.damageable) {
            continue;
        }
        CombatBlow blow;
        blow.player = view.player;
        blow.critter = id;
        blow.damage = dealt(damage->damage * m_sim.scales.damage);
        blow.breath = breath.has_value();
        blow.gated = gated;
        blow.breathGap = critter.definition->rules().playerBreathGap;
        blow.flags = damage->flags;
        blow.origin = centre;
        if (breath.has_value()) {
            // Flat along the beam, however steeply it falls (CritterFirePlayerCollide's
            // NormalVector2D), or flat from where it starts where the fighter's rules say so.
            const Vec3 alongBeam = approximateFlatUnit(breath->end - breath->origin);
            blow.direction = critter.definition->rules().breathPushFromOrigin
                                 ? flatWayOr(feet - breath->origin, alongBeam)
                                 : alongBeam;
        } else if (swingPush) {
            blow.direction = critter.moveNode.blowPush(bodyOrigin, feet);
            if (critter.definition->rules().unitBlowPush) {
                blow.direction = flatWay(blow.direction, critter.yaw);
            }
        } else {
            blow.direction = flatWay(feet - critter.position, critter.yaw);
        }
        if (!gated) {
            critter.struckThisMove.push_back(view.player);
        }
        m_sim.blows.push_back(blow);
    }
    // After the players, CritterNodeEnemyCollide (0x800359F0, critter.c 6900-6950) strikes each
    // of the swarm with the blow's point within its radius across, by the fast length
    // (LineCylinderCollide), and its half height up or down of its coll_pos, each grown by the
    // reach, passing one whose fxhittime[0] runs while the blow harms: the record's harm at the
    // level's enemy damage, by no player and of no damage type, driven by twice the node's travel
    // over the native frame (0x80346478).
    if (damage->type != AttackDefinition::kBlow || swarmFrames <= 0 ||
        (critter.definition->rules().portRules & CritterRules::kSparesSwarm) != 0) {
        return;
    }
    const f32 swarmHarm = damage->damage * m_sim.scales.damage;
    const Vec3 drive = MoveNodeTrail::kPushScale * critter.moveNode.travel();
    for (s32 frame = 0; frame < swarmFrames; ++frame) {
        for (const EnemyBody& body : m_swarm) {
            if ((swarmHarm > 0.0f && body.worldHeld) ||
                approximateFlatLength(centre - body.centre) > body.radius + reach ||
                std::abs(centre.y - body.centre.y) > body.halfHeight + reach) {
                continue;
            }
            m_sim.tramples.push_back({body.id, swarmHarm, centre, drive});
        }
    }
}

void Combatant::shoot(const Actor& critter, s32 id, const Mat4& moveFrame, s32 damageIndex,
                      std::span<const EnemyView> players) {
    const AttackDefinition* damage = critter.definition->damage(damageIndex);
    if (damage == nullptr) {
        return;
    }
    CombatShot shot;
    shot.data = critter.definition;
    shot.critter = id;
    shot.damageIndex = damageIndex;
    // The launch point follows the move's node, but the offset and facing use the body.
    shot.origin = Vec3{moveFrame[3]} + damageOffset(critter, damage->offset);
    shot.forward = Vec3{portable::sin(critter.yaw), 0.0f, portable::cos(critter.yaw)};
    if (const EnemyView* target = viewOf(players, critter.moveTarget); target != nullptr) {
        const f32 height = critter.definition->rules().projectileTargetHeight;
        shot.target =
            target->position + Vec3{0.0f, height >= 0 ? height : 0.5f * target->height, 0.0f};
    }
    shot.rate = attackRate(critter);
    // Sized with the drawn body: its reach and radii as CritterDoTexmodNode sizes them
    // (0x8003D410-0x8003D424), its art as CritterDoSfxSub does (0x8003DE1C-0x8003DE4C).
    shot.scale = drawnScale(critter);
    shot.damageScale = m_sim.scales.damage;
    shot.endVisual = critter.stock->definition.projectileEndVisual;
    if (damage->speed > 0) {
        shot.birthLife = critter.stock->projectileLifetime;
    }
    if ((damage->behaviorFlags & AttackDefinition::kCurbed) != 0 && critter.curbSeconds > 0.0f) {
        shot.birthLife = critter.curbSeconds;
    }
    shot.realm = m_sim.realm;
    m_sim.shots.push_back(shot);
    if (critter.definition->sound(damage->sound) != nullptr) {
        holdOwnEffect();
    }
}

/** Where the target stood when the move looked, the record's offset turned with the body
 * (CritterDoTexmodNode with c->targetPos); the level's projectiles keep it as a web. */
void Combatant::plant(const Actor& critter, s32 id, s32 damageIndex) {
    if (!critter.attackTarget.has_value()) {
        return;
    }
    const AttackDefinition* damage = critter.definition->damage(damageIndex);
    if (damage == nullptr) {
        return;
    }
    CombatShot shot;
    shot.data = critter.definition;
    shot.critter = id;
    shot.damageIndex = damageIndex;
    shot.origin = *critter.attackTarget + damageOffset(critter, damage->offset);
    shot.forward = Vec3{portable::sin(critter.yaw), 0.0f, portable::cos(critter.yaw)};
    shot.rate = attackRate(critter);
    shot.scale = drawnScale(critter);
    shot.damageScale = m_sim.scales.damage;
    shot.realm = m_sim.realm;
    m_sim.shots.push_back(shot);
    if (critter.definition->sound(damage->sound) != nullptr) {
        holdOwnEffect();
    }
}

void Combatant::cue(Actor& critter, s32 id, s32 index, const Vec3& position,
                    std::optional<std::string_view> node, const AttackDefinition* damage,
                    std::optional<s32> player) {
    const CritterData& data = *critter.definition;
    // CritterDoSfx lays every SFXX offset, and CritterDoSfxSub sizes every effect, by the drawn
    // shrink (0x8003D8A8-0x8003D8D4, 0x8003DE1C-0x8003DE4C). Laid in the world, an effect takes
    // the body's drawn scale; hung on the drawn body, it takes the shrink again over the scale
    // the draw composes into it (pbTraverseDrawObjects, 0x800C7A70).
    const f32 shrink = drawnShrink(critter);
    for (s32 at = index, guard = 0; at >= 0 && guard < 8; ++guard) {
        const CombatEffectDefinition* record = data.sound(at);
        if (record == nullptr) {
            break;
        }
        if ((record->flags & effect_flags::kHidesBody) != 0) {
            critter.hidden = true;
        }
        CombatCue out;
        out.critter = id;
        const bool skin = (record->flags & effect_flags::kSkin) != 0;
        if (skin) {
            critter.skin = record;
            critter.skinAge = 0;
        }
        out.tree = !skin && record->shows() ? record->tree : std::string{};
        out.sound = record->soundFor(m_sim.realm);
        out.soundPosition = Vec3{modelTransform(critter)[3]};
        // A dying great one's sounds carry whole; the rest fade with distance.
        out.attenuated = critter.move < 0 || data.moves()[static_cast<usize>(critter.move)].type !=
                                                 MoveDefinition::kDeath;
        // Explicit positions are already world-space. Only a parent transform
        // rotates an offset; impact marks must not inherit the attacker's yaw.
        out.position = position + record->offset * drawnScale(critter);
        out.yaw = record->follows() ? critter.yaw : 0.0f;
        out.scale = record->scale * drawnScale(critter);
        out.life = record->life;
        // CritterDoSfxSub maps SFXX 0x800000 to StartFXTree's 0x20000000:
        // play once even with a positive lifetime (Garm's death body lasts 300s).
        out.loop = (record->flags & effect_flags::kNoLoop) == 0;
        const Vec3 offset =
            (record->offset + (damage != nullptr ? damage->offset : Vec3{0})) * shrink;
        if (damage != nullptr) {
            out.pitchYaw = {damage->pitch, damage->yaw};
        }
        out.follows = record->follows();
        out.shakes = (record->flags & effect_flags::kShakes) != 0;
        out.arena = (record->flags & effect_flags::kArenaCue) != 0;
        out.untilNextMove = (record->flags & effect_flags::kUntilNextMove) != 0;
        critter.moveEffect |= out.untilNextMove;
        // Without a root/entity/global parenting override, a move effect uses its
        // active animated node. Hit marks have no requested attachment.
        constexpr u32 kAlternateParent = effect_flags::kOtherParent | effect_flags::kRootParent |
                                         effect_flags::kAtInitialRoot | effect_flags::kDetached |
                                         effect_flags::kBodyParent;
        // Garm's hand-ball tracks rely on the animated root's lift.
        const bool root =
            record->follows() &&
            (record->flags & (effect_flags::kOtherParent | effect_flags::kDetached)) == 0;
        if (root && !out.tree.empty()) {
            const usize rootIndex = critter.branch.value_or(0);
            const auto& nodes = critter.stock->tree->nodes;
            const s32 attachment = (record->flags & effect_flags::kRootParent) != 0
                                       ? nodes[rootIndex].parent
                                       : static_cast<s32>(rootIndex);
            out.rootAttachment = attachment < 0;
            Mat4 parent = modelTransform(critter);
            if (attachment >= 0) {
                const auto& attachmentName = nodes[static_cast<usize>(attachment)].name;
                out.node = attachmentName;
                parent = attachmentTransform(critter, attachmentName);
            }
            out.nodeOffset = offset;
            out.position = Vec3{parent * Vec4{offset, 1.0f}};
            out.scale = record->scale * shrink;
            out.follows = true;
        } else if ((record->flags & effect_flags::kAtInitialRoot) != 0 && !record->follows()) {
            out.position = critter.initialRoot + record->offset * drawnScale(critter);
            out.follows = false;
            out.yaw = 0;
        } else if (node.has_value() && !out.tree.empty() &&
                   (record->flags & kAlternateParent) == 0) {
            out.node = *node;
            out.nodeOffset = offset;
            out.position = Vec3{attachmentTransform(critter, *node) * Vec4{offset, 1.0f}};
            out.scale = record->scale * shrink;
            out.follows = true;
        } else if ((record->flags & effect_flags::kDetached) != 0) {
            // A move's unattached effect is placed at the active node once. Damage
            // cues instead supply their already-resolved world point in position.
            out.position =
                node.has_value()
                    ? Vec3{attachmentTransform(critter, *node) * Vec4{record->offset, 1.0f}}
                    : position + record->offset * drawnScale(critter);
            out.follows = false;
            // CritterDoSfxSub's detached branch calls SfxSetMat with the body's
            // orientation. In particular A13 must open ahead of the Lich, not
            // along the world's +Z axis after he has turned.
            out.yaw = critter.yaw;
        }
        if (out.node.has_value() || out.rootAttachment) {
            const Mat4 parent = out.rootAttachment ? modelTransform(critter)
                                                   : attachmentTransform(critter, *out.node);
            out.placement = CritterArea::placement(parent, out.nodeOffset, out.pitchYaw);
        }
        if (player.has_value()) {
            out.playerAttachment = player;
            out.node.reset();
            out.rootAttachment = false;
            out.placement.reset();
            out.nodeOffset = record->offset * shrink;
            out.scale = record->scale * shrink;
            out.follows = true;
        }
        if (!out.tree.empty() || !out.sound.empty() || out.shakes || out.arena) {
            m_sim.cues.push_back(std::move(out));
        }
        at = record->link;
    }
}

} // namespace gdl::game
