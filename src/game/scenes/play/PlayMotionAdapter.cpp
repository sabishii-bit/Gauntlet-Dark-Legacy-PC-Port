#include "game/scenes/play/PlayMotionAdapter.h"

#include <cmath>
#include <string_view>

#include "engine/core/Types.h"

#include "game/bosses/BossTraits.h"
#include "game/bosses/LegendItems.h"
#include "game/players/PowerupEffects.h"
#include "game/players/SceneryStepAdapter.h"

namespace gdl::game {
namespace {
constexpr s32 kTurboCrowd = 15;
constexpr f32 kStrongThrowScale = 2.0f;
constexpr std::string_view kTaggedSound = "S_TAGGED";
constexpr f32 kTaggedVolume = 180.0f / 255.0f;
}

void PlayMotionAdapter::launchWeapon(usize index, const Vec3& direction, f32 scale, bool spreads) {
    if (index < m_party.size()) {
        m_combat.arsenal.launchWeapon(m_party.simulation()[index].actor,
                                      m_party.simulation()[index].figure.get(), direction, scale,
                                      spreads, assistedAim(index, direction), std::nullopt,
                                      m_party.simulation()[index].cursorAiming);
    }
}

std::optional<Vec3> PlayMotionAdapter::assistedAim(usize index, const Vec3& direction) const {
    if (m_session.services().config != nullptr && !m_session.services().config->combat.autoAim) {
        return std::nullopt;
    }

    return m_combat.attacks.aim(m_party.simulation()[index].actor, direction,
                                m_encounter.attackTargets(),
                                m_party.simulation()[index].cursorAiming);
}

std::vector<CameraSubject> PlayMotionAdapter::advancePartyMotion(s32 ticks, f32 seconds,
                                                                 const SessionInputs::Frame& inputs,
                                                                 bool held) {
    m_session.recordMotion(!held);
    std::vector<PlayerActor> importedBefore;
    std::vector<bool> importedCaptured;
    if (m_session.world()->imported()) {
        importedBefore.reserve(m_party.size());
        importedCaptured.reserve(m_party.size());
        for (const auto& player : m_party.members()) {
            importedBefore.push_back(player.actor);
            importedCaptured.push_back(player.capture.active());
        }
    }
    const f32 sharedYaw = m_session.world()->imported() ? m_cameras.simulationCamera().yaw
                          : m_cameras.bossCameraOn()    ? m_session.bossCamera().yaw()
                                                        : m_cameras.sharedCamera().yaw();
    const std::vector<f32> yaws = m_cameras.movementYaws(sharedYaw);
    std::vector<CameraSubject> subjects = stepParty(inputs, held, yaws, ticks, seconds);
    if (auto* imported = m_session.world()->imported()) {
        for (usize i = 0; i < m_party.size(); ++i) {
            auto& player = m_party.simulation()[i];
            if (player.departed || player.life != PlayerLife::Standing || player.ghost ||
                player.combo.riding || importedCaptured[i] || player.capture.active() ||
                player.transport.active()) {
                continue;
            }
            auto& actor = player.actor;
            if (!held) {
                imported->touchScenery(actor.player(), importedBefore[i].position(),
                                       actor.position(), actor.radius(), actor.height());
            }
            const Vec3 corrected = imported->resolveMovement(
                importedBefore[i].position(), actor.position(), actor.radius(), actor.height());
            if (glm::distance(corrected, actor.position()) > .00001f ||
                !std::isfinite(corrected.x) || !std::isfinite(corrected.y) ||
                !std::isfinite(corrected.z)) {
                SceneryStepAdapter::apply(actor, importedBefore[i], m_session.world()->collision(),
                                          corrected, seconds);
            }
            subjects[i] = {actor.position(), actor.followPoint(), actor.height() * .5f};
        }
    }
    return subjects;
}

bool PlayMotionAdapter::waitInTower(s32 player) {
    for (usize i = 0; i < m_party.size(); ++i) {
        PlayerRuntime& runtime = m_party.simulation()[i];
        if (runtime.actor.player() != player) {
            continue;
        }
        if (runtime.life != PlayerLife::InTower) {
            runtime.life = PlayerLife::InTower;
            perform(i, PartyMotion::Action::Fallen);
        }
        runtime.towerPrompt = false;
        m_dialogue.sumnerVisit.release(player);
        return true;
    }
    return false;
}

std::vector<CameraSubject> PlayMotionAdapter::stepParty(std::span<const PlayInput> inputs,
                                                        bool held, std::span<const f32> yaws,
                                                        s32 ticks, f32 seconds) {
    return PartyMotion::step(m_party.simulation(), inputs, held, yaws, ticks, seconds,
                             m_session.world()->collision(), *this);
}

void PlayMotionAdapter::perform(usize i, PartyMotion::Action action) {
    const auto audioScope =
        m_audio.soundScope({33, 0, 1, static_cast<u8>(m_party.member(i).actor.player())},
                           static_cast<u32>(action) + 1);
    switch (action) {
    case PartyMotion::Action::NoPotion: m_hudLayer.postHelp(HelpMessages::kNoPotion, i); break;
    case PartyMotion::Action::Ram:
        m_combat.attacks.ramBarrels(i, m_party.simulation(), m_encounter.attackTargets());
        break;
    case PartyMotion::Action::ThrowWeapon:
        launchWeapon(i, m_party.simulation()[i].actor.facing(), 1.0f, true);
        break;
    case PartyMotion::Action::FamiliarShot:
        m_combat.arsenal.launchFamiliar(m_party.simulation()[i].actor,
                                        m_party.simulation()[i].figure.get(),
                                        assistedAim(i, m_party.simulation()[i].actor.facing()),
                                        m_party.simulation()[i].cursorAiming);
        break;
    case PartyMotion::Action::StrongThrow:
        launchWeapon(i, m_party.simulation()[i].actor.facing(), kStrongThrowScale, true);
        break;
    case PartyMotion::Action::SuperShot:
        m_combat.arsenal.launchSuperShot(
            m_party.simulation()[i].actor, m_party.simulation()[i].figure.get(),
            m_party.simulation()[i].cursorAiming
                ? std::nullopt
                : assistedAim(i, m_party.simulation()[i].actor.facing()));
        break;
    case PartyMotion::Action::ShieldPotion:
        m_combat.attacks.shieldPotion(i, m_party.simulation());
        break;
    case PartyMotion::Action::ItemAttack:
        m_combat.attacks.useItemAttack(i, m_party.simulation());
        break;
    case PartyMotion::Action::UsePotion: m_combat.attacks.usePotion(i, m_party.simulation()); break;
    case PartyMotion::Action::ThrowPotion:
        m_combat.arsenal.throwPotion(
            m_party.simulation()[i].actor,
            m_party.simulation()[i].figure != nullptr
                ? m_party.simulation()[i].figure->animator().potionThrowTicks()
                : 0,
            m_party.simulation()[i].figure != nullptr
                ? m_party.simulation()[i].figure->animator().player().generation()
                : 0);
        break;
    case PartyMotion::Action::FirstFoot:
    case PartyMotion::Action::SecondFoot: {
        const auto& actor = m_party.members()[i].actor;
        const auto water =
            m_session.world()->collision().liquidAt(actor.position(), actor.height(), 0);
        m_audio.playFootstep(
            action == PartyMotion::Action::SecondFoot,
            LevelSoundscape::footingOf(m_party.simulation()[i].floor.flags,
                                       PowerupEffects::of(actor.save().progress().inventory).armor,
                                       water && water->y > actor.position().y));
        break;
    }
    case PartyMotion::Action::Melee:
        m_combat.attacks.melee(i, m_party.simulation(), m_encounter.attackTargets());
        break;
    case PartyMotion::Action::Tagged:
        m_hudLayer.postHelp(HelpMessages::kNowIt, i);
        m_audio.playNamed(kTaggedSound, kTaggedVolume);
        break;
    case PartyMotion::Action::ComboStart:
        m_combat.attacks.comboStart(i, m_party.simulation());
        break;
    case PartyMotion::Action::Fallen:

        m_party.simulation()[i].mikey.clear();
        m_party.simulation()[i].mikeyFigure.reset();
        if (m_session.device() != nullptr) {
            PartyPickups::dropKeys(*m_session.device(), *m_session.world(),
                                   m_party.simulation()[i]);
        }

        m_party.simulation()[i].towerPrompt = !m_session.world()->isTower();
        break;
    }
}

void PlayMotionAdapter::updateTransporters(s32 ticks, f32 seconds, bool held) {
    m_travel.transporters.animate(seconds);
    if (held) {
        return;
    }
    for (usize i = 0; i < m_party.size(); ++i) {
        auto& runtime = m_party.simulation()[i];
        auto& actor = runtime.actor;
        auto& transport = runtime.transport;
        if (runtime.life != PlayerLife::Standing || runtime.capture.active() || runtime.ghost) {
            transport.clear();
            continue;
        }
        if (transport.active()) {
            if (auto destination = transport.update(ticks)) {
                if (const auto floor =
                        m_session.world()->collision().floorAt(*destination, 4.0f, 10.0f)) {
                    destination->y = floor->y + PlayerActor::kFootClearance;
                    actor.place(*destination);
                    m_hudLayer.postHelp(HelpMessages::kTransporter, i);
                } else {
                    transport.cancel();
                }
            }
            continue;
        }
        const auto source =
            m_travel.transporters.contact(actor.position(), actor.radius(), actor.height());
        transport.observeContact(source.has_value());
        if (!source || !transport.armed() ||
            (runtime.figure != nullptr && runtime.figure->animator().entering())) {
            continue;
        }
        if (const auto destination = m_travel.transporters.landing(
                *source, actor.radius(), m_session.world()->collision(), m_cameras.cameraFor(actor),
                PlayCameraChain::cameraView());
            destination && transport.begin(*destination)) {
            const auto sound = LevelTransporters::soundForRealm(m_session.world()->ref().realmId);
            if (!sound.empty()) {
                const auto audioScope =
                    m_audio.soundScope({43, 0, 1, static_cast<u8>(actor.player())}, 1);
                m_audio.playNamed(sound);
            }
        }
    }
}

void PlayMotionAdapter::stepSelector(usize i, const SelectorInput& input, s32 elapsed) {
    const auto audioScope =
        m_audio.soundScope({32, 0, 1, static_cast<u8>(m_party.member(i).actor.player())}, 1);
    m_hudLayer.hud.stepSelector(m_party.simulation()[i].actor, input, elapsed, m_audio,
                                m_session.world()->ref().isSecret());
}

void PlayMotionAdapter::advanceTurbo(usize i, s32 elapsed, f32 duration) {
    const auto audioScope =
        m_audio.soundScope({32, 0, 1, static_cast<u8>(m_party.member(i).actor.player())}, 2);
    m_combat.attacks.updateTurbo(
        i, elapsed, duration, m_party.simulation(), [this](s32 id, usize index) {
            const bool crowd = m_combat.opponents.enemies().inView() >= kTurboCrowd;
            if (id == HelpMessages::kUseCombo) {
                if (crowd && m_party.standingCount() > 1) {
                    m_hudLayer.postHelp(id, index);
                }
            } else if (id != HelpMessages::kUseTurbo || crowd) {
                m_hudLayer.postHelp(id, index);
            }
        });
}

void PlayMotionAdapter::thrownImpact(usize i, f32 damage) {
    m_encounter.hurt(i, damage, HurtKind::Blow, HurtSource::Directed);
}

std::optional<Vec3> PlayMotionAdapter::aim(usize i) const {
    return assistedAim(i, m_party.simulation()[i].actor.facing());
}

Vec3 PlayMotionAdapter::limitMovement(usize index, const Vec3& before, const Vec3& after) const {
    return m_cameras.limitStep(index, before, after);
}

PlayerDeed PlayMotionAdapter::attackDeed(usize i, bool strong, bool moved,
                                         const Vec3& facing) const {
    const s32 chain = m_party.simulation()[i].figure != nullptr
                          ? m_party.simulation()[i].figure->animator().meleeChain()
                          : 0;
    return m_combat.attacks.attackDeed(m_party.simulation()[i].actor, strong,
                                       m_encounter.attackTargets(), moved, chain, facing);
}

PlayerDeed PlayMotionAdapter::automaticMeleeDeed(usize i, const Vec3& facing) const {
    if (m_session.services().config == nullptr || !m_session.services().config->combat.autoMelee) {
        return PlayerDeed::None;
    }
    return m_combat.attacks.automaticMeleeDeed(m_party.simulation()[i].actor,
                                               m_encounter.attackTargets(), facing);
}

std::optional<MeleeSense> PlayMotionAdapter::meleeSense(usize i, bool held,
                                                        const Vec3& facing) const {
    return m_combat.attacks.meleeSense(m_party.simulation()[i].actor, held,
                                       m_encounter.attackTargets(), facing);
}

std::optional<Vec3> PlayMotionAdapter::deathContact(usize i, f32 startYaw) const {
    return m_combat.attacks.deathContact(i, startYaw, m_party.simulation(),
                                         m_encounter.attackTargets());
}

std::optional<Vec3> PlayMotionAdapter::grabDeath(usize i, s32 ticks, bool allowed, f32 startYaw) {
    return m_combat.attacks.grabDeath(i, ticks, allowed, startYaw, m_party.simulation(),
                                      m_encounter.attackTargets());
}

bool PlayMotionAdapter::chainsHeldMelee() const {
    return m_session.services().config != nullptr && m_session.services().config->combat.autoMelee;
}

Vec3 PlayMotionAdapter::itemStep(usize i, const Vec3& from, const Vec3& to) const {
    const PlayerActor& actor = m_party.simulation()[i].actor;
    return m_combat.fixtures.pushOut(actor, m_combat.opponents.itemStep(actor, from, to));
}

CreatureStep PlayMotionAdapter::resolveMovement(usize i, const Vec3& from, const Vec3& to,
                                                bool walled) const {
    const auto& player = m_party.members()[i];
    return m_combat.opponents.resolveMovement(
        player.actor, from, to,
        {.autoAttack = autoAttacks(i),
         .charging = player.figure != nullptr && player.figure->animator().shoving(),
         .walled = walled});
}

std::optional<Vec3> PlayMotionAdapter::startPoint() const {
    if (const WorldLocator* start = m_session.world()->startPoint(0)) {
        return start->position;
    }
    return std::nullopt;
}

ComboImpact PlayMotionAdapter::comboImpact(usize flier, usize thrower, f32 blow, const Vec3& from,
                                           const Vec3& to) {
    return m_combat.attacks.comboImpact(flier, thrower, blow, from, to, autoAttacks(flier),
                                        m_party.simulation(), m_encounter.attackTargets());
}

bool PlayMotionAdapter::flying(usize i) const {
    return m_session.cheats(m_party.member(i).actor.player()).noclip;
}

bool PlayMotionAdapter::bearsLegend(usize i) const {
    return riteRestrains() &&
           m_combat.opponents.bosses().legend().carriedBy(m_party.member(i).actor.player());
}

PartyMotion::Restraint PlayMotionAdapter::restraint(usize i) const {
    if (!riteRestrains()) {
        return {};
    }
    const Bosses& bosses = m_combat.opponents.bosses();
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

bool PlayMotionAdapter::autoAttacks(usize i) const {
    return m_session.services().config != nullptr &&
           m_session.services().config->combat.autoMelee &&
           m_party.simulation()[i].actor.save().autoAttack;
}

bool PlayMotionAdapter::riteRestrains() const {
    const ImportedLevel* imported = m_session.world()->imported();
    return imported == nullptr || imported->legendRiteRestrainsParty();
}
}
