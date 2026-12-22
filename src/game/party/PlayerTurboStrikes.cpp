#include <algorithm>
#include <limits>

#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"
#include "engine/world/AnimationPlayer.h"

#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/EffectFlags.h"
#include "game/level/BossKinds.h"
#include "game/level/ImportedLevel.h"
#include "game/party/AttackTargetId.h"
#include "game/party/PlayerAttacks.h"
#include "game/players/PowerupEffects.h"
namespace gdl::game {
namespace {
constexpr std::string_view kNoEffectTree = "NULLFX";
constexpr f32 kGasEffectGap = 0.5f;
bool playerAreaBlocked(const Vec3& from, const Vec3& to, const LevelFixtures& fixtures,
                       const LevelWorld& world) {
    constexpr f32 kProbeRadius = 0.1f;
    for (const Obstacle& barrel : fixtures.barrels().obstacles()) {
        if (barrel.blocksSegment(from, to, kProbeRadius)) {
            return true;
        }
    }
    const auto& rocks = fixtures.safeRocks();
    for (usize i = 0; i < rocks.size(); ++i) {
        if (rocks.standing(i) && rocks.rock(i).armor > 0 &&
            rocks.rock(i).obstacle.blocksSegment(from, to, kProbeRadius)) {
            return true;
        }
    }
    const StrikeHit probe{
        .centre = to, .radius = kProbeRadius, .damage = 1, .from = from, .swept = true};
    const auto& walls = world.walls();
    for (usize i = 0; i < walls.size(); ++i) {
        if (walls.standing(i) && walls.target(i, 0).reachedBy(probe)) {
            return true;
        }
    }
    return false;
}

}
ItemArchive* PlayerAttacks::moveEffectsOf(usize index, std::span<PlayerRuntime> players) {
    PlayerFigure* figure = index < players.size() ? players[index].figure.get() : nullptr;
    return figure != nullptr ? figure->effects() : nullptr;
}

ItemArchive* PlayerAttacks::moveEffectArchive(usize index, std::span<PlayerRuntime> players,
                                              std::string_view tree) {

    if (auto* archive = moveEffectsOf(index, players);
        archive != nullptr && archive->trees.find(tree)) {
        return archive;
    }
    return m_resources && m_resources->weapons.trees.find(tree) ? &m_resources->weapons : nullptr;
}

void PlayerAttacks::fireStrike(usize index, s32 strikeIndex, std::span<PlayerRuntime> players,
                               std::optional<Vec3> at, std::optional<usize> occurrence) {
    const auto prepared = prepareStrike(index, strikeIndex, players, at);
    if (!prepared) {
        return;
    }
    const StrikeEvents events{
        .tree =
            [this](ItemArchive& archive, std::string_view tree, const Vec3& position,
                   const EffectTrees::Setting& setting) {
                return std::optional{m_resources->effects.startSet(m_resources->device, archive,
                                                                   tree, position, setting)};
            },
        .particle =
            [this](ItemArchive& archive, const ParticleDescriptor& descriptor, u32 texture) {
                return std::optional{m_resources->effects.startParticles(
                    m_resources->device, archive, descriptor, texture, Mat4{1})};
            },
        .sound =
            [this, players](usize actor, usize, std::string_view sound) {
                if (players[actor].figure->voice().find(sound)) {
                    m_resources->audio.playFrom(players[actor].figure->voice(), sound);
                } else {
                    m_resources->audio.playNamed(sound);
                }
            },
        .shake =
            [this] {
                if (m_resources->shake != nullptr) {
                    m_resources->shake->start();
                }
            }};
    applyStrike(index, *prepared, players, occurrence, events, at);
}

std::optional<TurboEmission::Strike> PlayerAttacks::prepareStrike(usize index, s32 strikeIndex,
                                                                  std::span<PlayerRuntime> players,
                                                                  std::optional<Vec3> at) {
    if (!m_resources.has_value() || index >= players.size() || players[index].figure == nullptr) {
        return std::nullopt;
    }
    const ClassStats* stats = m_resources->classes.stats(players[index].actor.save().character);
    if (stats == nullptr || strikeIndex < 0 ||
        static_cast<usize>(strikeIndex) >= stats->moveStrikes.size()) {
        return std::nullopt;
    }
    const MoveStrike& strike = stats->moveStrikes[static_cast<usize>(strikeIndex)];
    const PlayerActor& actor = players[index].actor;
    const Vec3 facing = actor.facing();
    const Vec3 base = at.value_or(actor.position());
    f32 effectSeconds = 0;
    if (strike.effect >= 0 && static_cast<usize>(strike.effect) < stats->moveEffects.size()) {
        const MoveEffect& effect = stats->moveEffects[static_cast<usize>(strike.effect)];
        if (const auto* archive = moveEffectArchive(index, players, effect.tree)) {

            effectSeconds = TurboEmission::effectSeconds(
                effect, &archive->trees.tree(*archive->trees.find(effect.tree)));
        }
    }
    const s32 partner = players[index].combo.partner;
    const bool partnerAvailable = partner >= 0 && static_cast<usize>(partner) < players.size();
    const f32 meleeDamage = meleeDamageOf(index, players);
    return TurboEmission::prepare(
        *stats, strikeIndex,
        {actor.save().character, base, facing, at.has_value(), partnerAvailable}, meleeDamage,
        effectSeconds);
}

bool PlayerAttacks::applyStrike(usize index, const TurboEmission::Strike& prepared,
                                std::span<PlayerRuntime> players, std::optional<usize> occurrence,
                                const StrikeEvents& events, std::optional<Vec3> at) {
    const auto& actor = players[index].actor;
    const Vec3 base = at.value_or(actor.position());
    const Vec3 facing = actor.facing();
    const s32 partner = players[index].combo.partner;
    const bool partnerAvailable = partner >= 0 && static_cast<usize>(partner) < players.size();

    u32 id = 0;
    if (prepared.carrier) {
        id = m_strikes.start(prepared.volume, actor.player(), base, facing,
                             meleeDamageOf(index, players), prepared.effectSeconds);
        m_sim.strikeSources.push_back(StrikeSource{id,
                                                   index,
                                                   prepared.row,
                                                   {},
                                                   m_resources->multiplayer != nullptr
                                                       ? *m_resources->multiplayer
                                                       : MultiplayerMode::Normal,
                                                   prepared.volume.damageType});
    }

    u32 previousEffect = 0;
    const auto& animator = players[index].figure->animator();
    const auto tag = [&](u32 effect, usize ordinal) {
        if (effect != 0 && occurrence && *occurrence < TurboMove::kMaxCheckpointRows &&
            ordinal <= std::numeric_limits<u16>::max() && !at && !partnerAvailable &&
            PlayerAnimator::rollbackTurboAction(animator.action())) {
            m_resources->effects.tag(effect,
                                     {actor.player(), animator.player().generation(),
                                      static_cast<u16>(*occurrence), static_cast<u16>(ordinal)});
        }
    };
    for (usize ordinal = 0; ordinal < prepared.effects.size(); ++ordinal) {
        const auto& emission = prepared.effects[ordinal];
        const MoveEffect& effect = emission.authored;
        if (emission.shake && events.shake) {
            events.shake();
        }
        if (emission.particle) {
            const u32 shown =
                startParticles(index, *emission.particle, previousEffect, players, events);
            tag(shown, ordinal);
            previousEffect = 0;
            continue;
        }
        previousEffect = 0;
        if (!effect.sound.empty() && events.sound) {
            events.sound(index, ordinal, effect.sound);
        }
        std::optional<MoveAttachment> attachment;
        if (emission.attachment) {
            const auto& authored = *emission.attachment;
            MoveAttachment parent;
            parent.actor = authored.actor == TurboEmission::Actor::Partner
                               ? static_cast<usize>(partner)
                               : index;
            parent.strike = authored.carrier ? id : 0;
            parent.bodyParent = authored.bodyParent;
            parent.local = authored.local;
            attachment = parent;
        }
        ItemArchive* archive = moveEffectArchive(index, players, effect.tree);
        if (effect.tree.empty() || effect.tree == kNoEffectTree || archive == nullptr) {
            if (attachment && attachment->strike != 0) {
                m_sim.moveAttachments.push_back(*attachment);
            }
            continue;
        }
        const auto started =
            events.tree(*archive, effect.tree, emission.position, emission.setting);
        if (!started) {
            return false;
        }
        const u32 shown = *started;
        tag(shown, ordinal);
        previousEffect = shown;
        if (attachment && (shown != 0 || attachment->strike != 0)) {
            attachment->effect = shown;
            m_sim.moveAttachments.push_back(*attachment);
        }
        if (shown != 0 && emission.carriesFlight) {
            m_sim.strikeEffects.push_back(StrikeEffect{id, shown});
        }
    }
    updateMoveAttachments(players);
    return true;
}

void PlayerAttacks::updateMoveAttachments(std::span<PlayerRuntime> players) {
    if (!m_resources) {
        return;
    }
    std::erase_if(m_sim.moveAttachments, [&](const MoveAttachment& attachment) {
        auto& effects = m_resources->effects;
        if (!effects.playing(attachment.effect) && m_strikes.find(attachment.strike) == nullptr) {
            return true;
        }
        if (attachment.actor >= players.size() || players[attachment.actor].figure == nullptr ||
            players[attachment.actor].life == PlayerLife::InTower ||
            players[attachment.actor].departed) {
            effects.stop(attachment.effect);
            m_strikes.stop(attachment.strike);
            return true;
        }
        const auto& player = players[attachment.actor];
        const auto& save = player.actor.save();
        const Mat4 body =
            player.figure->placement(player.capture.body().value_or(player.actor.transform()), save,
                                     PowerupEffects::of(save.progress().inventory));
        const Mat4 parent = attachment.bodyParent ? body : player.figure->rootAttachment(body);
        const Mat4 placement = parent * attachment.local;
        effects.placeAt(attachment.effect, placement);
        m_strikes.placeArea(attachment.strike, placement);
        return false;
    });
}

u32 PlayerAttacks::startParticles(usize index, const TurboEmission::Particle& emission, u32 parent,
                                  std::span<PlayerRuntime> players, const StrikeEvents& events) {
    if (!m_resources || index >= players.size()) {
        return 0;
    }
    ItemArchive* archive = moveEffectsOf(index, players);
    ItemArchive* textureArchive = nullptr;
    u32 textureSlot = 0;
    for (ItemArchive* candidate : {archive, &m_resources->weapons}) {
        if (candidate == nullptr) {
            continue;
        }
        const auto slot = candidate->textures.find(emission.descriptor.texture);
        if (slot && !candidate->textures.entry(*slot).external() &&
            !candidate->textures.entry(*slot).noPicture) {
            textureArchive = candidate;
            textureSlot = *slot;
            break;
        }
    }
    if (textureArchive == nullptr) {
        log::warn("Player particles: no texture {}", emission.descriptor.texture);
        return 0;
    }
    ParticleEffect particle;
    particle.actor = index;
    particle.parent = emission.previousEffect ? parent : 0;
    particle.node = emission.node;
    particle.offset = emission.offset;
    if (particle.parent == 0 && emission.partnerFallback) {
        const s32 partner = players[index].combo.partner;
        if (partner >= 0 && static_cast<usize>(partner) < players.size()) {
            particle.actor = static_cast<usize>(partner);
            particle.node.clear();
        }
    }
    const auto started = events.particle(*textureArchive, emission.descriptor, textureSlot);
    if (!started) {
        return 0;
    }
    particle.effect = *started;
    const u32 shown = particle.effect;
    m_sim.particleEffects.push_back(std::move(particle));
    updateParticles(players);
    return shown;
}

void PlayerAttacks::updateParticles(std::span<PlayerRuntime> players) {
    if (!m_resources) {
        return;
    }
    std::erase_if(m_sim.particleEffects, [&](const ParticleEffect& particle) {
        auto& effects = m_resources->effects;
        if (!effects.playing(particle.effect)) {
            return true;
        }
        if (particle.actor >= players.size() || players[particle.actor].figure == nullptr ||
            players[particle.actor].life == PlayerLife::InTower ||
            players[particle.actor].departed) {
            effects.stop(particle.effect);
            return true;
        }
        const auto& player = players[particle.actor];
        const auto& save = player.actor.save();
        Mat4 placement =
            player.figure->placement(player.capture.body().value_or(player.actor.transform()), save,
                                     PowerupEffects::of(save.progress().inventory));
        if (particle.parent != 0) {
            bool found = false;
            for (usize i = 0; i < effects.count(); ++i) {
                if (effects.effect(i).id == particle.parent) {
                    placement = effects.effect(i).transform();
                    found = true;
                    break;
                }
            }
            if (!found) {
                effects.stop(particle.effect);
                return true;
            }
        } else if (!particle.node.empty()) {
            placement = player.figure->attachment(placement, particle.node).value_or(placement);
        }
        effects.placeAt(particle.effect, glm::translate(placement, particle.offset));
        return false;
    });
}

void PlayerAttacks::presentStrikeHit(usize index, const MoveStrike& row, const Vec3& at,
                                     std::span<PlayerRuntime> players, bool sound) {
    if (!m_resources || index >= players.size()) {
        return;
    }
    ItemArchive* archive = moveEffectsOf(index, players);
    const ClassStats* stats = m_resources->classes.stats(players[index].actor.save().character);
    if (archive == nullptr || stats == nullptr || row.hitEffect < 0 ||
        static_cast<usize>(row.hitEffect) >= stats->moveEffects.size()) {
        return;
    }
    const MoveEffect& effect = stats->moveEffects[static_cast<usize>(row.hitEffect)];
    if ((effect.flags & effect_flags::kShakes) != 0 && m_resources->shake != nullptr) {
        m_resources->shake->start();
    }
    if (!effect.tree.empty() && archive->trees.find(effect.tree).has_value()) {
        m_resources->effects.start(m_resources->device, *archive, effect.tree, at, effect.scale);
    }
    if (sound && !effect.sound.empty()) {
        m_resources->audio.playNamed(effect.sound);
    }
}

void PlayerAttacks::updateStrikes(f32 seconds, std::span<PlayerRuntime> players,
                                  const Targets& targets) {
    if (!m_resources) {
        return;
    }
    for (const auto& hit : advanceStrikes(seconds, players)) {
        dispatchStrikeHit(hit, players, targets);
    }
    targets.fixtures.settleBlasts(players, targets.fixtureHost);
    finishStrikes();
}

std::vector<StrikeHit> PlayerAttacks::advanceStrikes(f32 seconds,
                                                     std::span<PlayerRuntime> players) {
    if (!m_resources.has_value()) {
        return {};
    }
    updateParticles(players);
    updateMoveAttachments(players);
    for (auto& source : m_sim.strikeSources) {
        for (auto& contact : source.contacts) {
            contact.remaining -= seconds;
        }
    }
    return m_strikes.update(seconds, &m_resources->world.collision());
}

std::vector<MissileTarget> PlayerAttacks::strikeContacts(const StrikeHit& hit,
                                                         const StrikeSource& source,
                                                         const Targets& targets) const {
    std::vector<MissileTarget> result;
    for (const auto& target : strikeTargets(targets)) {
        MissileTarget contactTarget = target;
        if (!hit.swept && AttackTargetId::fromId(target.id).family() == TargetFamily::Enemy) {

            contactTarget.base.y = hit.centre.y;
        }
        if (!contactTarget.reachedBy(hit)) {
            continue;
        }
        const auto contact =
            std::ranges::find(source.contacts, target.id, &StrikeSource::Contact::target);
        if (contact == source.contacts.end() || contact->remaining <= 0) {
            result.push_back(target);
        }
    }
    return result;
}

void PlayerAttacks::dispatchStrikeHit(const StrikeHit& hit, std::span<PlayerRuntime> players,
                                      const Targets& targets) {
    const auto source = std::ranges::find(m_sim.strikeSources, hit.strike, &StrikeSource::strike);
    if (source == m_sim.strikeSources.end() || source->actor >= players.size()) {
        return;
    }
    const auto& owner = players[source->actor].actor;
    const ClassStats* stats = m_resources->classes.stats(owner.save().character);
    if (stats == nullptr || source->row < 0 ||
        static_cast<usize>(source->row) >= stats->moveStrikes.size()) {
        return;
    }
    MoveStrike row = stats->moveStrikes[static_cast<usize>(source->row)];
    row.damageType = source->damageType;
    bool stoppedByPlayer = false;
    if (source->multiplayer == MultiplayerMode::Hurt && (row.damageType & damage::kMagic) == 0) {
        for (usize index = 0; index < players.size(); ++index) {
            auto& player = players[index];
            if (player.actor.player() == hit.owner || player.life != PlayerLife::Standing ||
                player.departed || player.arrival.active()) {
                continue;
            }
            const Vec3 toward = player.actor.position() - hit.centre;
            const f32 across = portable::hypot(toward.x, toward.z);
            StrikeHit contact = hit;
            constexpr f32 kNearShare = 0.3f;
            constexpr f32 kNearCone = 0.85f;
            if (!hit.swept && across < kNearShare * (hit.radius + player.actor.radius())) {
                contact.arc *= kNearCone;
            }
            if (!contact.reaches(player.actor.position(), player.actor.radius(),
                                 player.actor.height())) {
                continue;
            }
            constexpr f32 kCoverFrom = 10.0f;
            if (!hit.swept && across > kCoverFrom &&
                playerAreaBlocked(hit.centre, player.actor.followPoint(), targets.fixtures,
                                  m_resources->world)) {
                continue;
            }
            const u32 armor = PowerupEffects::of(player.actor.save().progress().inventory).armor;
            if (hit.swept && (armor & armor::kReflects) != 0) {
                m_strikes.hitPlayer(hit.strike, true, hit.from);
                m_resources->audio.playNamed("S_RICOCHET");
                for (const auto& effect : m_sim.strikeEffects) {
                    if (effect.strike == hit.strike) {
                        m_resources->effects.redirect(effect.effect, hit.from,
                                                      -hit.facing * row.speed);
                        m_resources->effects.shortenLifetime(effect.effect, 1, 10);
                    }
                }
                stoppedByPlayer = true;
                break;
            }
            if (player.effectGap <= 0) {
                constexpr f32 kAreaPush = 0.25f;
                Vec3 direction = hit.swept ? hit.facing : Vec3{toward.x, 0, toward.z};
                if (!hit.swept && across > 0) {
                    direction *= kAreaPush / across;
                }
                u32 flags = row.damageType;
                if (!hit.swept && hit.damage < 5) {
                    flags = (flags & ~damage::kKnocks) | damage::kNoHitEffect;
                }
                targets.attackHost.hurtByAttack(index, hit.damage, HurtKind::Blow,
                                                {flags, direction});
                if ((row.damageType & damage::kGas) != 0) {
                    player.effectGap = kGasEffectGap;
                } else if (hit.damage > 2) {
                    f32 gap = hit.hitGap;
                    if (hit.swept) {
                        const bool passThrough = (row.damageType & damage::kSuperShot) != 0;
                        const std::string_view tree =
                            row.hitEffect >= 0 &&
                                    static_cast<usize>(row.hitEffect) < stats->moveEffects.size()
                                ? stats->moveEffects[static_cast<usize>(row.hitEffect)].tree
                                : std::string_view{};
                        gap = passThrough ? 1.0f
                                          : PlayerMissiles::hitGap(
                                                moveEffectsOf(source->actor, players), tree);
                    }
                    player.effectGap = gap;
                }
            }
            if (hit.swept && (row.damageType & damage::kSuperShot) != 0 &&
                (row.damageType & damage::kReflect) != 0 && row.hitEffect >= 0 && hit.damage > 2) {
                presentStrikeHit(source->actor, row, player.actor.position(), players, false);
                source->damageType &= ~damage::kSuperShot;
            }
            if (hit.swept && (row.damageType & damage::kSuperShot) == 0) {
                presentStrikeHit(source->actor, row, player.actor.followPoint(), players);
                m_strikes.hitPlayer(hit.strike, false, hit.from);
                stoppedByPlayer = true;
                break;
            }
        }
    }
    if (stoppedByPlayer) {
        return;
    }
    targets.fixtures.shootScenery(hit.centre, hit.radius);
    for (const MissileTarget& target : strikeContacts(hit, *source, targets)) {
        auto contact =
            std::ranges::find(source->contacts, target.id, &StrikeSource::Contact::target);

        if (contact != source->contacts.end() && contact->remaining > 0) {
            continue;
        }

        constexpr f32 kProjectileGap = 0.25f;
        constexpr f32 kPassThroughExtraGap = 3.0f;
        const f32 baseGap = hit.swept ? kProjectileGap : hit.hitGap;
        const bool passThrough = (row.damageType & damage::kSuperShot) != 0;
        const f32 gap =
            hit.damage > 2 ? baseGap + (passThrough ? kPassThroughExtraGap : 0.0f) : 0.0f;
        if (contact == source->contacts.end()) {
            source->contacts.push_back({target.id, gap});
        } else {
            contact->remaining = gap;
        }
        Vec3 effectPoint = target.base;
        if (const AttackTargetId struck = AttackTargetId::fromId(target.id);
            struck.family() == TargetFamily::Enemy) {
            const s32 kind = targets.opponents.enemies().kindOf(struck.index());
            if (kind >= 0 && kind < kEnemyKindCount) {

                effectPoint.y += enemyKind(kind).attentionHeight;
            }
        }
        strikeTarget(target, hit.damage, row.damageType, owner, players, targets,
                     BlowSource::Turbo);
        presentStrikeHit(source->actor, row, effectPoint, players);
    }
}

void PlayerAttacks::finishStrikes() {
    std::erase_if(m_sim.strikeSources, [this](const StrikeSource& source) {
        return m_strikes.find(source.strike) == nullptr;
    });
    std::erase_if(m_sim.strikeEffects, [this](const StrikeEffect& pair) {
        if (m_strikes.find(pair.strike) != nullptr) {
            return false;
        }
        m_resources->effects.stop(pair.effect);
        return true;
    });
}

}
