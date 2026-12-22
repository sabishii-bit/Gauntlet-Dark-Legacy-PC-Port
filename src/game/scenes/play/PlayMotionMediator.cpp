#include "game/scenes/play/PlayMotionMediator.h"

#include <string_view>

#include "engine/core/Types.h"

#include "game/bosses/BossTraits.h"
#include "game/bosses/LegendItems.h"
#include "game/players/PowerupEffects.h"

namespace gdl::game {
namespace {
constexpr s32 kTurboCrowd = 15;
constexpr f32 kStrongThrowScale = 2.0f;
constexpr std::string_view kTaggedSound = "S_TAGGED";
constexpr f32 kTaggedVolume = 180.0f / 255.0f;
}

void PlayMotionMediator::launchWeapon(usize index, const Vec3& direction, f32 scale, bool spreads) {
    if (index < m_party.size()) {
        m_combat.attacksFor(m_encounter)
            .launchWeapon(index, direction, scale, spreads, assistedAim(index, direction));
    }
}

std::optional<Vec3> PlayMotionMediator::assistedAim(usize index, const Vec3& direction) const {
    if (m_level.services().config != nullptr && !m_level.services().config->combat.autoAim) {
        return std::nullopt;
    }

    return m_combat.attacksFor(m_encounter).aim(index, direction);
}

std::vector<CameraSubject>
PlayMotionMediator::advancePartyMotion(s32 ticks, f32 seconds, const SessionInputs::Frame& inputs,
                                       bool held) {
    m_combat.recordMotion(!held);
    const f32 sharedYaw = m_level.world()->imported() ? m_cameras.simulationCamera().yaw
                          : m_cameras.bossCameraOn()  ? m_cameras.bossCamera().yaw()
                                                      : m_cameras.sharedCamera().yaw();
    const std::vector<f32> yaws = m_cameras.movementYaws(sharedYaw);
    return m_party.move(inputs, held, yaws, ticks, seconds, *this);
}
bool PlayMotionMediator::waitInTower(s32 player) {
    for (usize i = 0; i < m_party.size(); ++i) {
        const PlayerRuntime& runtime = m_party.member(i);
        if (runtime.actor.player() != player) {
            continue;
        }
        m_party.waitInTower(i, *this);
        m_dialogue.releaseReader(player);
        return true;
    }
    return false;
}

std::vector<CameraSubject> PlayMotionMediator::stepParty(std::span<const PlayInput> inputs,
                                                         bool held, std::span<const f32> yaws,
                                                         s32 ticks, f32 seconds) {
    return m_party.step(inputs, held, yaws, ticks, seconds, *this);
}

void PlayMotionMediator::perform(usize i, PartyMotion::Action action) {
    if (m_party.member(i).departed) {
        return;
    }
    const auto audioScope =
        m_audio.soundScope({33, 0, 1, static_cast<u8>(m_party.member(i).actor.player())},
                           static_cast<u32>(action) + 1);
    switch (action) {
    case PartyMotion::Action::NoPotion: m_hudLayer.postHelp(HelpMessages::kNoPotion, i); break;
    case PartyMotion::Action::Ram: m_combat.attacksFor(m_encounter).ramBarrels(i); break;
    case PartyMotion::Action::ThrowWeapon:
        launchWeapon(i, m_party.member(i).actor.facing(), 1.0f, true);
        break;
    case PartyMotion::Action::FamiliarShot:
        m_combat.attacksFor(m_encounter)
            .launchFamiliar(i, assistedAim(i, m_party.member(i).actor.facing()));
        break;
    case PartyMotion::Action::StrongThrow:
        launchWeapon(i, m_party.member(i).actor.facing(), kStrongThrowScale, true);
        break;
    case PartyMotion::Action::SuperShot:
        m_combat.attacksFor(m_encounter)
            .launchSuperShot(i, m_party.member(i).cursorAiming
                                    ? std::nullopt
                                    : assistedAim(i, m_party.member(i).actor.facing()));
        break;
    case PartyMotion::Action::ShieldPotion: m_combat.attacksFor(m_encounter).shieldPotion(i); break;
    case PartyMotion::Action::ItemAttack: m_combat.attacksFor(m_encounter).useItemAttack(i); break;
    case PartyMotion::Action::UsePotion: m_combat.attacksFor(m_encounter).usePotion(i); break;
    case PartyMotion::Action::ThrowPotion: m_combat.attacksFor(m_encounter).throwPotion(i); break;
    case PartyMotion::Action::FirstFoot:
    case PartyMotion::Action::SecondFoot: {
        const auto& actor = m_party.members()[i].actor;
        const auto water =
            m_level.world()->collision().liquidAt(actor.position(), actor.height(), 0);
        m_audio.playFootstep(
            action == PartyMotion::Action::SecondFoot,
            LevelSoundscape::footingOf(m_party.member(i).floor.flags,
                                       PowerupEffects::of(actor.save().progress().inventory).armor,
                                       water && water->y > actor.position().y));
        break;
    }
    case PartyMotion::Action::Melee: m_combat.attacksFor(m_encounter).melee(i); break;
    case PartyMotion::Action::Tagged:
        m_hudLayer.postHelp(HelpMessages::kNowIt, i);
        m_audio.playNamed(kTaggedSound, kTaggedVolume);
        break;
    case PartyMotion::Action::ComboStart: m_combat.attacksFor(m_encounter).comboStart(i); break;
    case PartyMotion::Action::Fallen: m_party.onFallen(i); break;
    }
}

void PlayMotionMediator::stepSelector(usize i, const SelectorInput& input, s32 elapsed) {
    const auto audioScope =
        m_audio.soundScope({32, 0, 1, static_cast<u8>(m_party.member(i).actor.player())}, 1);
    m_hudLayer.stepSelector(i, input, elapsed);
}

void PlayMotionMediator::advanceTurbo(usize i, s32 elapsed, f32 duration) {
    const auto audioScope =
        m_audio.soundScope({32, 0, 1, static_cast<u8>(m_party.member(i).actor.player())}, 2);
    m_combat.attacksFor(m_encounter)
        .advanceTurbo(i, elapsed, duration, [this](s32 id, usize index) {
            const bool crowd = m_combat.opponents().enemies().inView() >= kTurboCrowd;
            if (id == HelpMessages::kUseCombo) {
                if (crowd && m_party.standingCount() > 1) {
                    m_hudLayer.postHelp(id, index);
                }
            } else if (id != HelpMessages::kUseTurbo || crowd) {
                m_hudLayer.postHelp(id, index);
            }
        });
}

void PlayMotionMediator::thrownImpact(usize i, f32 damage) {
    m_encounter.hurt(i, damage, HurtKind::Blow, HurtSource::Directed);
}

std::optional<Vec3> PlayMotionMediator::aim(usize i) const {
    return assistedAim(i, m_party.member(i).actor.facing());
}

Vec3 PlayMotionMediator::limitMovement(usize index, const Vec3& before, const Vec3& after) const {
    return m_cameras.limitStep(index, before, after);
}

PlayerDeed PlayMotionMediator::attackDeed(usize i, bool strong, bool moved,
                                          const Vec3& facing) const {
    const s32 chain =
        m_party.member(i).figure != nullptr ? m_party.member(i).figure->animator().meleeChain() : 0;
    return m_combat.attacksFor(m_encounter).attackDeed(i, strong, moved, chain, facing);
}

PlayerDeed PlayMotionMediator::automaticMeleeDeed(usize i, const Vec3& facing) const {
    if (m_level.services().config == nullptr || !m_level.services().config->combat.autoMelee) {
        return PlayerDeed::None;
    }
    return m_combat.attacksFor(m_encounter).automaticMeleeDeed(i, facing);
}

std::optional<MeleeSense> PlayMotionMediator::meleeSense(usize i, bool held,
                                                         const Vec3& facing) const {
    return m_combat.attacksFor(m_encounter).meleeSense(i, held, facing);
}

std::optional<Vec3> PlayMotionMediator::deathContact(usize i, f32 startYaw) const {
    return m_combat.attacksFor(m_encounter).deathContact(i, startYaw);
}

std::optional<Vec3> PlayMotionMediator::grabDeath(usize i, s32 ticks, bool allowed, f32 startYaw) {
    return m_combat.attacksFor(m_encounter).grabDeath(i, ticks, allowed, startYaw);
}

bool PlayMotionMediator::chainsHeldMelee() const {
    return m_level.services().config != nullptr && m_level.services().config->combat.autoMelee;
}

Vec3 PlayMotionMediator::itemStep(usize i, const Vec3& from, const Vec3& to) const {
    const PlayerActor& actor = m_party.member(i).actor;
    return m_combat.fixtures().pushOut(actor, m_combat.opponents().itemStep(actor, from, to));
}

CreatureStep PlayMotionMediator::resolveMovement(usize i, const Vec3& from, const Vec3& to,
                                                 bool walled) const {
    const auto& player = m_party.members()[i];
    return m_combat.opponents().resolveMovement(
        player.actor, from, to,
        {.autoAttack = autoAttacks(i),
         .charging = player.figure != nullptr && player.figure->animator().shoving(),
         .walled = walled});
}

std::optional<Vec3> PlayMotionMediator::startPoint() const {
    if (const WorldLocator* start = m_level.world()->startPoint(0)) {
        return start->position;
    }
    return std::nullopt;
}

ComboImpact PlayMotionMediator::comboImpact(usize flier, usize thrower, f32 blow, const Vec3& from,
                                            const Vec3& to) {
    return m_combat.attacksFor(m_encounter)
        .comboImpact(flier, thrower, blow, from, to, autoAttacks(flier));
}

bool PlayMotionMediator::flying(usize i) const {
    return m_party.cheats(m_party.member(i).actor.player()).noclip;
}

bool PlayMotionMediator::bearsLegend(usize i) const {
    return riteRestrains() &&
           m_combat.bosses().legend().carriedBy(m_party.member(i).actor.player());
}

PartyMotion::Restraint PlayMotionMediator::restraint(usize i) const {
    if (!riteRestrains()) {
        return {};
    }
    const Bosses& bosses = m_combat.bosses();
    const LegendRite& rite = bosses.legend();
    PartyMotion::Restraint held;
    if (const Vec3* boss = bosses.position(); boss != nullptr && rite.holdsParty()) {
        held.faceToward = *boss;
    }
    if (rite.restrainsParty()) {
        held.potionsBarred = true;
        if (const BossView view = bosses.view(); view.engaged) {
            held.axisPace = legendStagingOf(view.kind).partyPace;
        }
    }
    held.potionsBarred = held.potionsBarred || bearsLegend(i);
    return held;
}

bool PlayMotionMediator::autoAttacks(usize i) const {
    return m_level.services().config != nullptr && m_level.services().config->combat.autoMelee &&
           m_party.member(i).actor.save().autoAttack;
}

bool PlayMotionMediator::riteRestrains() const {
    const ImportedLevel* imported = m_level.world()->imported();
    return imported == nullptr || imported->legendRiteRestrainsParty();
}
}
