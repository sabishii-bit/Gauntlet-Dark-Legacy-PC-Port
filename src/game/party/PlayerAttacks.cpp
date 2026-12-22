#include "game/party/PlayerAttacks.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/PortableMath.h"
#include "engine/world/AnimationPlayer.h"

#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/hud/HelpMessages.h"
#include "game/level/Chests.h"
#include "game/level/ImportedLevel.h"
#include "game/party/AttackTargetId.h"
#include "game/party/PlayerPowerups.h"
#include "game/party/PotionEmission.h"
#include "game/players/MagicPerks.h"
#include "game/players/PowerupEffects.h"
namespace gdl::game {
namespace {
constexpr f32 kWaveSpent = 0.33f;
constexpr f32 kWaveHarm = 1.5f;
void applyRunEffect(const BlowRules& rules, std::span<PlayerRuntime> players, s32 player,
                    BlowSource source, BlowOutcome outcome, BlowTarget target, bool telling) {
    for (PlayerRuntime& runtime : players) {
        if (runtime.actor.player() != player) {
            continue;
        }
        const PowerupEffects worn = PowerupEffects::of(runtime.actor.save().progress().inventory);
        const BlowReport blow{.source = source,
                              .outcome = outcome,
                              .target = target,
                              .timeStopped = PlayerPowerups::timeStopped(players),
                              .invulnerable = worn.invulnerable(),
                              .invisible = worn.invisible()};
        switch (rules.runEffect(blow).value_or(originalRunEffect(blow))) {
        case RunEffect::Nothing: break;
        case RunEffect::Count: runtime.streak.record(false); break;
        case RunEffect::CountAsOriginal: runtime.streak.record(telling); break;
        }
        return;
    }
}

}
void PlayerAttacks::appendBindingDigest(NativeStateDigest& digest) const {
    digest.flag(m_resources.has_value());
    if (m_resources) {
        const auto& resources = *m_resources;
        digest.resource(&resources.world.layout());
        digest.flag(resources.weapons.loaded());
        if (resources.weapons.loaded()) {
            digest.resource(&resources.weapons);
        }
        digest.flag(resources.shake != nullptr);
        digest.flag(resources.multiplayer != nullptr);
        if (resources.multiplayer) {
            digest.value(*resources.multiplayer);
        }
        digest.value(resources.acquisitionCone);
    }
}

bool PlayerAttacks::appendNativeDigest(NativeStateDigest& digest) const {
    digest.string("PlayerAttacks.native.1");
    appendBindingDigest(digest);
    digest.value(m_sim);
    return m_strikes.appendNativeDigest(digest) && digest.good();
}

bool PlayerAttacks::appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const {
    if (!canRestoreLocal(saved)) {
        digest.invalidate();
        return false;
    }
    digest.string("PlayerAttacks.native.1");
    appendBindingDigest(digest);
    digest.value(saved.m_state);
    return m_strikes.appendLocalDigest(digest, saved.m_strikes) && digest.good();
}

void PlayerAttacks::saveLocal(LocalSnapshot& saved) const {
    saved.m_state = m_sim;
    m_strikes.saveLocal(saved.m_strikes);
    saved.m_owner = this;
    saved.m_lifetime = m_restoreOwner;
    saved.m_epoch = m_localEpoch;
}

bool PlayerAttacks::canRestoreLocal(const LocalSnapshot& saved) const {
    const auto lifetime = saved.m_lifetime.lock();
    return saved.m_owner == this && lifetime && lifetime == m_restoreOwner &&
           saved.m_epoch == m_localEpoch && m_strikes.canRestoreLocal(saved.m_strikes);
}

bool PlayerAttacks::restoreLocal(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    m_sim = saved.m_state;
    m_strikes.restoreLocal(saved.m_strikes);
    return true;
}

void PlayerAttacks::bind(const Resources& resources) {
    clear();
    m_resources.emplace(resources);
}
void PlayerAttacks::forget(usize index, s32 seat) {
    const auto release = [&](const auto& row) {
        if (row.actor != index) {
            return false;
        }
        if (m_resources) {
            m_resources->effects.stop(row.effect);
        }
        return true;
    };
    std::erase_if(m_sim.particleEffects, release);
    std::erase_if(m_sim.items, release);
    std::erase_if(m_sim.moveAttachments, release);
    std::erase_if(m_sim.shields, release);
    std::erase_if(m_sim.potions, [seat](const PotionBurst& burst) {
        return burst.impact.owner == seat;
    });
    for (const auto& source : m_sim.strikeSources) {
        if (source.actor == index) {
            m_strikes.stop(source.strike);
        }
    }
    finishStrikes();
    if (seat >= 0 && static_cast<usize>(seat) < m_sim.deathSounds.size()) {
        m_sim.deathSounds[static_cast<usize>(seat)].reset();
    }
}

void PlayerAttacks::clear() {
    ++m_localEpoch;
    if (m_resources.has_value()) {
        for (const auto& particle : m_sim.particleEffects) {
            m_resources->effects.stop(particle.effect);
        }
        for (const auto& item : m_sim.items) {
            m_resources->effects.stop(item.effect);
        }
        for (const StrikeEffect& effect : m_sim.strikeEffects) {
            m_resources->effects.stop(effect.effect);
        }
        for (const MoveAttachment& attachment : m_sim.moveAttachments) {
            m_resources->effects.stop(attachment.effect);
        }
        for (const PotionShield& shield : m_sim.shields) {
            m_resources->effects.stop(shield.effect);
        }
    }
    m_strikes.clear();
    m_sim.particleEffects.clear();
    m_sim.strikeEffects.clear();
    m_sim.moveAttachments.clear();
    m_sim.strikeSources.clear();
    m_sim.shields.clear();
    m_sim.potions.clear();
    m_sim.items.clear();
    m_sim.deathSounds.fill(std::nullopt);
    m_resources.reset();
}
void PlayerAttacks::countEnemyBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                   s32 player, BlowSource source, const Enemies& enemies, s32 id,
                                   bool stood) {

    if (enemies.heightOf(id) <= kLowEnemy) {
        return;
    }
    const bool alive = enemies.alive(id);
    applyRunEffect(blowRulesOf(targets), players, player, source,
                   stood && !alive ? BlowOutcome::Killed : BlowOutcome::Hurt, BlowTarget::Enemy,
                   !stood || !alive);
}

void PlayerAttacks::countCritterBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                     s32 player, BlowSource source, const Critters& critters,
                                     s32 id, bool stood) {
    const bool down = !critters.alive(id) || critters.dying(id);
    applyRunEffect(blowRulesOf(targets), players, player, source,
                   stood && down ? BlowOutcome::Killed : BlowOutcome::Hurt, BlowTarget::Critter,
                   !stood || down);
}

void PlayerAttacks::countBossBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                  s32 player, BlowSource source, const BossView& before,
                                  const Bosses& bosses) {
    const bool alive = bosses.view().alive;
    applyRunEffect(blowRulesOf(targets), players, player, source,
                   before.alive && !alive ? BlowOutcome::Killed : BlowOutcome::Hurt,
                   BlowTarget::Boss, !before.alive || !before.awake || !alive);
}

void PlayerAttacks::countGeneratorBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                       s32 player, BlowSource source, const Generators& huts,
                                       s32 id, bool stood) {
    const bool destroyed = stood && !huts.standing(id);
    applyRunEffect(blowRulesOf(targets), players, player, source,
                   destroyed ? BlowOutcome::Destroyed : BlowOutcome::Hurt, BlowTarget::Generator,
                   destroyed);
}

f32 PlayerAttacks::meleeDamageOf(usize index, std::span<const PlayerRuntime> players) const {
    if (!m_resources.has_value() || index >= players.size()) {
        return PlayerMissiles::kLeastDamage;
    }
    const CharacterSave& save = players[index].actor.save();
    const ClassStats* stats = m_resources->classes.stats(save.character);
    if (stats == nullptr) {
        return PlayerMissiles::kLeastDamage;
    }
    const StatBlock block = characterStats(*stats, save);

    return PlayerMissiles::damageFor(block.strength());
}

void PlayerAttacks::updateTurbo(usize index, s32 ticks, f32 seconds,
                                std::span<PlayerRuntime> players,
                                const std::function<void(s32, usize)>& help) {
    if (!m_resources.has_value()) {
        return;
    }
    if (index >= players.size() || players[index].departed || players[index].figure == nullptr) {
        return;
    }
    const TurboMove::Events events{
        .announce = [&help, index](s32 id) { help(id, index); },
        .dim =
            [this, index, players](f32 amount) {
                m_resources->dimmer.ask(amount);
                players[index].glow.raise(BodyGlow::kStrike);
            },

        .volley = {},
        .strike = {},
        .identifiedVolley =
            [this, index, players](const TurboMove::Volley& volley) {
                const auto& actor = players[index].actor;
                auto* figure = players[index].figure.get();
                if (const auto weapon = m_resources->arsenal.weaponThrow(
                        actor, figure->animator().attackSeconds())) {
                    const auto emission = TurboEmission::volley(
                        *weapon, volley.direction,
                        PowerupEffects::of(actor.save().progress().inventory).weapon);
                    std::optional<MissileRelease> release;
                    if (const u32 identity = volley.emissionIdentity();
                        identity != 0 &&
                        PlayerAnimator::rollbackTurboAction(figure->animator().action())) {
                        release = MissileRelease{actor.save().character,
                                                 figure->animator().player().generation(), false, 0,
                                                 identity};
                    }
                    m_resources->arsenal.launchWeapon(actor, figure, emission.weapon.direction,
                                                      emission.weapon.scale, emission.spreads,
                                                      emission.weapon.target, release, false,
                                                      PlayerArsenal::WeaponMode::Volley);
                }
            },
        .identifiedStrike =
            [this, index, players](const TurboMove::Strike& strike) {
                const auto action = players[index].figure->animator().action();
                fireStrike(index, strike.row, players, std::nullopt,
                           PlayerAnimator::rollbackTurboAction(action) ? std::optional{strike.slot}
                                                                       : std::nullopt);
            }};
    stepTurbo(index, ticks, seconds, players, events,
              [&](std::string_view voice) { cry(index, voice, players); });
}

void PlayerAttacks::stepTurbo(usize index, s32 ticks, f32 seconds, std::span<PlayerRuntime> players,
                              const TurboMove::Events& events,
                              const std::function<void(std::string_view)>& cry) {
    TurboMeter& meter = players[index].turbo;
    const PlayerAnimator& body = players[index].figure->animator();
    TurboMove& move = players[index].move;
    const ClassStats* stats = m_resources->classes.stats(players[index].actor.save().character);
    if (body.turboBegan()) {
        if (const std::string_view voice = move.begin(body.action(), stats, meter);
            !voice.empty()) {
            cry(voice);
        }
    }
    move.advance(body.action(), body.player().frame(), players[index].actor.facing(), stats, meter,
                 events);
    if (body.action() == PlayerAnimator::Action::Shove) {
        meter.drain(seconds);
    } else if (players[index].life == PlayerLife::Standing && !body.turboing() &&
               meter.fill(seconds)) {
        events.announce(HelpMessages::kUseTurbo);
    }

    if (players[index].life == PlayerLife::Standing && !body.turboing() &&
        meter.held() >= TurboMeter::kStrongCost && meter.held() < TurboMeter::kFull) {
        events.announce(HelpMessages::kUseCombo);
    }
    meter.step(ticks);
}

void PlayerAttacks::cry(usize index, std::string_view which, std::span<PlayerRuntime> players) {
    if (!m_resources.has_value()) {
        return;
    }
    PlayerFigure* body = index < players.size() ? players[index].figure.get() : nullptr;
    if (body == nullptr) {
        return;
    }
    const bool pain = which.starts_with("PAIN");
    const bool poison = which == "POISON";
    const bool pojo =
        (PowerupEffects::of(players[index].actor.save().progress().inventory).special &
         powerup::kPojo) != 0;
    if (pojo && (pain || poison || which == "DIE1" || which == "DIE2")) {

        const std::string_view name = poison || which == "DIE2" ? "S_POJOPOISON" : "S_POJOPAIN";
        const f32 volume = poison ? LevelSoundscape::kBarkVolume : LevelSoundscape::kPainVolume;
        if (pain || poison) {
            m_resources->audio.barkNamed(name, volume);
        } else {
            m_resources->audio.playNamed(name, volume);
        }
        return;
    }
    const std::string_view voice =
        classCode(players[index].actor.save().character % kStartingClassCount);
    const std::string name = std::format("S_{}{}", voice, which);
    if (which.starts_with("PAIN") || which == "POISON") {
        m_resources->audio.bark(body->voice(), name,
                                which == "POISON" ? LevelSoundscape::kBarkVolume
                                                  : LevelSoundscape::kPainVolume);
    } else {
        m_resources->audio.playFrom(body->voice(), name,
                                    which == "DIE1" ? LevelSoundscape::kPainVolume : 1.0f);
    }
}

void PlayerAttacks::melee(usize index, std::span<PlayerRuntime> players, const Targets& targets) {
    if (!m_resources || index >= players.size() || players[index].figure == nullptr) {
        return;
    }
    const PlayerActor& actor = players[index].actor;
    const PlayerAnimator& animator = players[index].figure->animator();

    const auto selected =
        meleeTarget(actor, targets, players[index].meleeFacing.value_or(actor.facing()),
                    actor.reach() + kStepReach);

    targets.fixtures.shootScenery(actor.position(), actor.reach() + kStepReach);
    if (!selected) {
        return;
    }
    const MissileTarget* target = &selected->body;
    f32 damage = meleeDamageOf(index, players);
    const auto worn = PowerupEffects::of(actor.save().progress().inventory);
    u32 flags = worn.weapon;
    if (worn.grown()) {
        damage *= 2;
    }
    constexpr f32 kHeavyScale = 2.0f;
    constexpr f32 kPowerScale = 3.0f;
    switch (animator.meleeBlow()) {
    case MeleeBlow::Heavy:
        damage *= kHeavyScale;
        flags |= EnemyHit::kKnockBack;
        break;
    case MeleeBlow::Kick:
        if (isCreature(target->id) && target->height <= kLowEnemy) {
            flags |= EnemyHit::kKnockDown;
        }
        break;
    case MeleeBlow::Power:
        damage *= kPowerScale;
        flags |= EnemyHit::kKnockDown;
        break;
    default: break;
    }
    const Vec3 point = target->base + Vec3{0, target->height * 0.5f, 0};

    Vec3 direction = actor.facing();
    direction.y = std::min(kBlowLift * damage, kBlowLiftMost);
    f32 credit = 0.0f;
    const AttackTargetId struck = AttackTargetId::fromId(target->id);
    switch (struck.family()) {
    case TargetFamily::Imported:
        if (auto* imported = m_resources->world.imported()) {
            imported->strike(struck.index(), damage, flags, actor.player());
        }
        return;
    case TargetFamily::Player:
        targets.attackHost.hurtByAttack(static_cast<usize>(struck.index()), damage, HurtKind::Burn,
                                        {flags, glm::normalize(target->base - actor.position())});
        return;
    case TargetFamily::Statue:

        targets.opponents.wakeStatue(static_cast<usize>(struck.index()));
        return;
    case TargetFamily::Switch:
    case TargetFamily::ItemStop:
    case TargetFamily::Potion:
    case TargetFamily::Chest: strikeSwitch(struck.id(), flags); return;
    case TargetFamily::Wall:
        targets.fixtures.strikeWall(static_cast<usize>(struck.index()), damage, flags);
        targets.fixtureHost.lesson(HelpMessages::kSecretWalls, index);
        break;
    case TargetFamily::Boss: {
        EnemyHit hit{
            damage, flags, direction, actor.player(), experienceLevel(actor.save().experience()),
            point,  true};
        hit.node = target->node;
        Bosses& bosses = targets.opponents.bosses();
        const BossView before = bosses.view();
        credit = bosses.hurt(hit, struck.index());
        countBossBlow(targets, players, actor.player(), BlowSource::Swing, before, bosses);
        break;
    }
    case TargetFamily::Critter: {
        const s32 critter = struck.index();
        const Critters& critters = targets.opponents.critters();
        const bool standing = critters.alive(critter) && !critters.dying(critter);
        credit = targets.opponents.strikeCritter(critter, damage, flags, direction, actor.player(),
                                                 point, true, players, target->node);
        countCritterBlow(targets, players, actor.player(), BlowSource::Swing, critters, critter,
                         standing);
        break;
    }
    case TargetFamily::Generator: {
        const s32 hut = struck.index();
        const Generators& huts = targets.opponents.generators();
        const bool stood = huts.standing(hut);
        targets.opponents.strikeGenerator(hut, damage, actor.player(), players);
        countGeneratorBlow(targets, players, actor.player(), BlowSource::Swing, huts, hut, stood);
        break;
    }
    case TargetFamily::Enemy: {
        const s32 enemy = struck.index();
        const Enemies& enemies = targets.opponents.enemies();
        const bool standing = enemies.alive(enemy);
        credit = targets.opponents.strikeEnemy(enemy, damage, flags, direction, actor.player(),
                                               players, true, point);
        countEnemyBlow(targets, players, actor.player(), BlowSource::Swing, enemies, enemy,
                       standing);
        break;
    }
    case TargetFamily::Barrel:
        targets.fixtures.strikeBarrel(static_cast<usize>(struck.index()), damage, actor.player(),
                                      players, targets.fixtureHost);
        targets.fixtures.settleBlasts(players, targets.fixtureHost);
        break;
    case TargetFamily::SafeRock:
    case TargetFamily::None: return;
    }
    if (credit > 0.0f) {
        targets.attackHost.meleeHit(actor.player());
    }
    healHit(actor.player(), flags, credit, point, players, targets);
}

void PlayerAttacks::shootPotion(const MissileImpact& impact, std::span<PlayerRuntime> players,
                                const Targets& targets) {
    if (!m_resources.has_value()) {
        return;
    }

    const s32 item = impact.target - AttackTargetId::of(TargetFamily::Potion, 0).id();
    const auto kind = m_resources->world.strikePotion(static_cast<usize>(item), impact.damage);
    if (!kind.has_value()) {
        return;
    }
    shatterPotion(*kind, impact.position);
    for (usize i = 0; i < players.size(); ++i) {
        if (players[i].actor.player() != impact.owner) {
            continue;
        }
        const s32 colour = m_resources->arsenal.resolvePotionKind(*kind);
        MissileImpact own;
        own.owner = impact.owner;
        own.position = impact.position;
        own.potion = colour;
        own.potency = kShotMagicShare * m_resources->arsenal.potionPowerOf(players[i].actor, *kind);
        own.damage = kPotionDamage *
                     damage::colourBonus(players[i].actor.save().color, static_cast<u32>(*kind));
        own.flags = damage::magicHeal(experienceLevel(players[i].actor.save().experience()));
        m_resources->arsenal.burstPotion(colour, impact.position, own.potency, true);
        beginPotion(own);
        targets.fixtureHost.lesson(HelpMessages::kShotMagic, i);
    }
}

void PlayerAttacks::usePotion(usize index, std::span<PlayerRuntime> players) {
    if (m_resources && index < players.size()) {
        if (const auto burst = m_resources->arsenal.usePotion(players[index].actor)) {
            beginPotion(*burst);
        }
    }
}

void PlayerAttacks::shatterPotion(s32 kind, const Vec3& position) {
    if (!m_resources) {
        return;
    }

    kind = m_resources->arsenal.resolvePotionKind(kind);
    MissileImpact impact;
    impact.owner = -1;
    impact.position = position;
    impact.potion = kind;
    impact.potency = 16;
    impact.damage = 32;
    m_resources->arsenal.burstPotion(kind, position, impact.potency, false);
    beginPotion(impact);
}

void PlayerAttacks::beginPotion(const MissileImpact& impact) {
    if (!m_resources) {
        return;
    }
    static constexpr std::array<std::string_view, 5> kTrees{"MP_FIRE", "MP_FIRE", "MP_ELEC",
                                                            "MP_LIGHT", "MP_ACID"};
    PotionBurst burst;
    burst.impact = impact;
    const auto kind = static_cast<usize>(std::clamp(impact.potion, 0, 4));
    if (const auto tree = m_resources->weapons.trees.find(kTrees[kind])) {
        const auto& sequences = m_resources->weapons.trees.tree(*tree).sequences;
        if (!sequences.empty()) {
            AnimationPlayer animation;
            animation.start(sequences[0], 0);
            burst.duration = std::max(1.0f / 30, animation.secondsPerFrame() *
                                                     static_cast<f32>(sequences[0].frames));
        }
    }
    m_sim.potions.push_back(std::move(burst));
}

void PlayerAttacks::enchantChests(PotionBurst& burst, f32 radius, f32 power,
                                  const Targets& targets) {
    const Chests& chests = targets.fixtures.chests();
    for (usize index = 0; index < chests.size(); ++index) {
        const Chests::Chest& chest = chests.chest(index);
        const s32 id = AttackTargetId::of(TargetFamily::Chest, static_cast<s32>(index)).id();
        if (!chest.shown || chest.gone || chest.state != Chests::kShut ||
            std::ranges::find(burst.hit, id) != burst.hit.end()) {
            continue;
        }
        const Vec3 offset = chest.box.centre - burst.impact.position;
        const f32 reach = radius + std::max(chest.box.halfAcross, chest.box.halfAlong);
        if (portable::hypot(offset.x, offset.z) > reach ||
            std::abs(offset.y) > radius + chest.box.height) {
            continue;
        }
        burst.hit.push_back(id);
        targets.fixtures.enchantChest(index, power);
    }
}

void PlayerAttacks::bless(PotionBurst& burst, f32 radius, std::span<const PlayerRuntime> players,
                          const Targets& targets) {
    for (usize i = 0; i < players.size(); ++i) {
        const PlayerActor& actor = players[i].actor;
        if (actor.player() != burst.impact.owner) {
            continue;
        }
        if (const auto perk =
                MagicPerk::of(actor.save().character, experienceLevel(actor.save().experience()))) {
            targets.fixtures.bless(burst.impact.position, radius, *perk, i, burst.blessed,
                                   targets.fixtureHost);
        }
        return;
    }
}

void PlayerAttacks::updatePotions(f32 seconds, std::span<PlayerRuntime> players,
                                  const Targets& targets) {
    for (PotionBurst& burst : m_sim.potions) {

        const f32 phase = 1.0f - burst.elapsed / burst.duration;
        burst.elapsed += seconds;
        if (phase <= kWaveSpent) {
            continue;
        }
        const f32 radius = burst.impact.potency * (1.0f + kWaveSpent - phase);
        const f32 power = burst.impact.damage * kWaveHarm * (phase - kWaveSpent);
        targets.fixtures.shootScenery(burst.impact.position, radius);
        const u32 flags = EnemyHit::kMagic | static_cast<u32>(burst.impact.potion) |
                          (burst.impact.flags & damage::kHeal);

        bless(burst, radius, players, targets);
        for (const MissileTarget& target : strikeTargets(targets)) {
            Vec3 direction =
                (target.surface.empty() ? target.base : target.pointNear(burst.impact.position)) -
                burst.impact.position;
            const bool outside =
                target.surface.empty()
                    ? portable::hypot(direction.x, direction.z) > radius + target.radius ||
                          std::abs(target.base.y - burst.impact.position.y) > radius + target.height
                    : !target.touches(burst.impact.position, radius);
            if (outside || std::ranges::find(burst.hit, target.id) != burst.hit.end()) {
                continue;
            }
            burst.hit.push_back(target.id);
            direction.y = 0;
            if (const f32 length = glm::length(direction); length > 0) {
                direction /= length;
            }
            const s32 byPlayer = burst.impact.owner;
            const AttackTargetId struck = AttackTargetId::fromId(target.id);
            if (struck.family() == TargetFamily::Statue) {

                targets.opponents.wakeStatue(static_cast<usize>(struck.index()));
                burst.struck = true;
                continue;
            }
            if (immuneToMagic(target.id, targets)) {
                continue;
            }
            burst.struck = true;
            switch (struck.family()) {
            case TargetFamily::Imported:
                if (auto* imported = m_resources->world.imported()) {
                    imported->strike(struck.index(), power, flags, byPlayer);
                }
                break;
            case TargetFamily::Boss: {
                EnemyHit hit;
                hit.damage = power;
                hit.flags = flags;
                hit.player = byPlayer;
                hit.direction = direction;
                for (const auto& player : players) {
                    if (player.actor.player() == byPlayer) {
                        hit.level = experienceLevel(player.actor.save().experience());
                    }
                }
                const Bosses& bosses = targets.opponents.bosses();
                const BossView before = bosses.view();
                const f32 credit = targets.opponents.bosses().hurt(hit, struck.index());
                countBossBlow(targets, players, byPlayer, BlowSource::Potion, before, bosses);
                healHit(byPlayer, flags, credit, target.base, players, targets);
                break;
            }
            case TargetFamily::Critter: {
                const s32 id = struck.index();
                const Critters& critters = targets.opponents.critters();
                const bool stood = critters.alive(id) && !critters.dying(id);
                const f32 credit = targets.opponents.strikeCritter(
                    id, power, flags, direction, byPlayer, target.base, false, players);
                countCritterBlow(targets, players, byPlayer, BlowSource::Potion, critters, id,
                                 stood);
                healHit(byPlayer, flags, credit, target.base, players, targets);
                break;
            }
            case TargetFamily::Generator:
                if (blowRulesOf(targets).generatorTakes(BlowSource::Potion)) {
                    targets.opponents.strikeGenerator(struck.index(), power, byPlayer, players);
                }
                break;
            case TargetFamily::Enemy: {
                const s32 id = struck.index();
                const Enemies& enemies = targets.opponents.enemies();
                const bool stood = enemies.alive(id);
                const f32 credit =
                    targets.opponents.strikeEnemy(id, power, flags, direction, byPlayer, players);
                countEnemyBlow(targets, players, byPlayer, BlowSource::Potion, enemies, id, stood);
                healHit(byPlayer, flags, credit, target.base, players, targets);
                break;
            }
            case TargetFamily::Barrel:
                targets.fixtures.strikeBarrel(static_cast<usize>(struck.index()), power, byPlayer,
                                              players, targets.fixtureHost);
                break;

            case TargetFamily::SafeRock:
            case TargetFamily::Wall:
            case TargetFamily::Switch:
            case TargetFamily::ItemStop:
            case TargetFamily::Potion:
            case TargetFamily::Chest:
            case TargetFamily::Statue:
            case TargetFamily::Player:
            case TargetFamily::None: break;
            }
        }
        enchantChests(burst, radius, power, targets);
    }

    targets.fixtures.settleBlasts(players, targets.fixtureHost);

    for (const PotionBurst& burst : m_sim.potions) {
        if (burst.elapsed < burst.duration || burst.struck) {
            continue;
        }
        for (usize i = 0; i < players.size(); ++i) {
            if (players[i].actor.player() == burst.impact.owner) {
                targets.fixtureHost.lesson(HelpMessages::kWastedMagic, i);
            }
        }
    }
    std::erase_if(m_sim.potions,
                  [](const PotionBurst& burst) { return burst.elapsed >= burst.duration; });
}

void PlayerAttacks::healHit(s32 owner, u32 flags, f32 credit, const Vec3& at,
                            std::span<PlayerRuntime> players, const Targets& targets) {
    if (damage::heals(flags)) {
        healFrom(owner, credit, at, players, targets);
    }
}

void PlayerAttacks::healFrom(s32 owner, f32 harm, const Vec3& at, std::span<PlayerRuntime> players,
                             const Targets& targets) {
    if (!m_resources.has_value() || harm <= 0.0f) {
        return;
    }
    const auto caster = std::ranges::find_if(players, [owner](const PlayerRuntime& runtime) {
        return runtime.actor.player() == owner && runtime.life == PlayerLife::Standing;
    });
    if (caster == players.end()) {
        return;
    }
    const s32 level = experienceLevel(caster->actor.save().experience());
    if (level < kHealingLevel) {
        return;
    }

    const auto healOne = [](PlayerRuntime& runtime, f32 amount) {
        heal(runtime.actor.save(), static_cast<s32>(std::lround(amount)));
    };
    const f32 given =
        harm * (kHealingShare + kHealingShareALevel * static_cast<f32>(level - kHealingLevel));
    healOne(*caster, given);
    const f32 reach = m_resources->arsenal.magicPowerOf(caster->actor);
    for (PlayerRuntime& other : players) {
        const Vec3 apart = other.actor.position() - caster->actor.position();
        if (&other != &*caster && other.life == PlayerLife::Standing && !other.departed &&
            portable::hypot(apart.x, apart.z) < reach) {
            healOne(other, given * kHealingOthers);
        }
    }
    if (m_resources->weapons.loaded()) {
        m_resources->effects.start(m_resources->device, m_resources->weapons, kHealingEffect, at);
    }
    targets.fixtureHost.lesson(HelpMessages::kHealingMagic,
                               static_cast<usize>(std::distance(players.begin(), caster)));
}

}
