#include "game/scenes/play/PlayPassageMediator.h"

#include <algorithm>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/party/PlayerPowerups.h"

namespace gdl::game {
bool PlayPassageMediator::leaveBy(usize portal) {
    const ExitPortals::Portal& exit = m_travel.portals.portal(portal);
    if (ExitPortals::returnsToTower(m_session.world->ref(), exit)) {
        m_session.sim.destination = LevelRef::tower();
        log::info("Portal {}: back to the tower", exit.tag);
        return true;
    }
    const bool reachable =
        exit.destination.has_value() &&
        LevelCatalog::unpacked(m_session.services->unpackedRoot, *exit.destination);
    if (reachable) {
        m_session.sim.destination = *exit.destination;
        log::info("Portal {}: on to {} ({})", exit.tag, m_session.sim.destination.name,
                  m_session.sim.destination.title);
        return true;
    }
    if (m_session.sim.refusedPortal != static_cast<s32>(portal)) {
        m_session.sim.refusedPortal = static_cast<s32>(portal);
        log::warn("Portal {}: its level is not unpacked; unpack it with gdlunpack --only "
                  "<level> (and its realm's items)",
                  exit.tag);
    }
    return false;
}

bool PlayPassageMediator::anyButton(const SessionInputs::Frame& inputs) const {
    return std::ranges::any_of(m_party.players, [&inputs](const PlayerRuntime& runtime) {
        const PlayerActor& actor = runtime.actor;
        const auto player = static_cast<usize>(actor.player());
        return player < inputs.size() && (inputs[player].menu.select || inputs[player].menu.back ||
                                          inputs[player].menu.start);
    });
}

PlayOutcome PlayPassageMediator::advanceDeparture(s32 ticks, f32 seconds,
                                                  const SessionInputs::Frame& inputs) {
    m_hudLayer.hud.help().clear();
    auto* imported = m_session.world->imported();
    const bool nativeDeparture = imported != nullptr && imported->departure().has_value();
    bool dying = false;
    for (usize i = 0; i < m_party.players.size(); ++i) {
        PlayerRuntime& runtime = m_party.players[i];
        if (runtime.life != PlayerLife::Dying) {
            if (nativeDeparture && runtime.life == PlayerLife::Standing && runtime.figure) {
                runtime.figure->animateDeparture(seconds);
            }
            continue;
        }
        if (runtime.figure != nullptr) {
            runtime.figure->animate(0.0f, ticks, seconds, PlayerDeed::Die);
        }
        if (runtime.figure == nullptr || runtime.figure->animator().dead()) {
            runtime.life = PlayerLife::InTower;
            m_motion.perform(i, PartyMotion::Action::Fallen);
        } else {
            dying = true;
        }
    }
    m_encounter.answerTowerPrompts(inputs);
    if (!nativeDeparture) {
        m_travel.departure.update(ticks);
    }
    m_travel.portals.animate(seconds);
    if (!nativeDeparture && m_travel.departure.started()) {
        std::vector<CameraSubject> subjects;
        for (usize i = 0; i < m_party.players.size(); ++i) {
            if (!m_party.isDown(i)) {
                const auto& actor = m_party.players[i].actor;
                subjects.push_back({actor.position() + m_travel.departure.displacement(),
                                    actor.followPoint() + m_travel.departure.displacement(),
                                    actor.height() * 0.5f});
            }
        }
        m_cameras.follow.update(subjects, m_session.world->cameraMarkers(),
                                m_session.world->cameraRange(), PlayCameraMediator::cameraView(),
                                seconds);
        if (m_session.sim.soloCameras) {
            m_cameras.followSeatCameras(m_cameras.partySubjects(m_travel.departure.displacement()),
                                        seconds);
        }
        if (imported) {
            imported->followCamera(subjects, seconds);
        }
    }

    if (!nativeDeparture && m_travel.departure.started()) {
        m_travel.transition.comeUp();
    }
    m_session.world->update(seconds, PlayerPowerups::timeStopped(m_party.players));
    bool nativeCovered = false;
    if (nativeDeparture) {
        if (const auto native = imported->departure(); native && native->finished) {
            if (!native->whiteFade) {
                m_travel.transition.comeUp();
            }
            nativeCovered = native->covered(m_travel.transition.covering());
        }
    }
    m_combat.effects.update(seconds);
    m_output.updateAmbience();
    return (nativeDeparture ? nativeCovered : m_travel.transition.covering()) && !dying
               ? PlayOutcome::Travel
               : PlayOutcome::Running;
}

void PlayPassageMediator::advanceEntrance(s32 ticks, f32 seconds,
                                          const SessionInputs::Frame& inputs) {
    const LevelInfo* entrance = m_session.world->level();
    m_cameras.watchOpponents(entrance != nullptr && entrance->earlyEnemies);
    m_travel.arrival.animate(seconds);
    for (const PlayerRuntime& runtime : m_party.players) {
        const std::unique_ptr<PlayerFigure>& figure = runtime.figure;
        if (figure != nullptr) {
            figure->animate(0.0f, ticks, seconds);
        }
    }
    m_combat.bossSequence.advanceLegend(0, m_combat.opponents.bosses(), m_party.players);
    m_session.world->update(seconds, PlayerPowerups::timeStopped(m_party.players));
    m_combat.opponents.armBoss(seconds);

    if (auto* imported = m_session.world->imported()) {
        const auto subjects = m_cameras.partySubjects(Vec3{0});
        imported->followCamera(subjects, seconds);
    }
    m_imported.holdImportedParty();
    m_output.updateAmbience();
    const bool cameraHandoff = m_travel.arrival.camera().active();

    const bool bossView = m_cameras.bossCameraOn();
    m_travel.arrival.advance(
        ticks, anyButton(inputs),
        bossView ? m_session.sim.bossCamera.camera().position : m_cameras.follow.camera().position,
        bossView ? m_session.sim.bossCamera.attention() : m_cameras.follow.attention());
    if (m_travel.arrival.takeTitleLanded()) {
        if (const LevelInfo* level = m_session.world->level();
            level != nullptr && !m_session.world->isTower()) {
            m_audio.announceTitle(level->flags);
        }
    }
    if (!m_travel.spawning()) {
        if (cameraHandoff && m_travel.arrival.camera().mode() == StartCamera::Mode::Standard) {
            std::vector<CameraSubject> subjects;
            for (const auto& player : m_party.players) {
                if (player.life == PlayerLife::Standing) {
                    subjects.push_back({player.actor.position(), player.actor.followPoint(),
                                        player.actor.height() * 0.5f});
                }
            }
            const auto everyone = m_cameras.partySubjects(Vec3{0.0f});
            for (s32 i = 0; i < StartCamera::kWarmSteps; ++i) {
                m_cameras.follow.update(
                    subjects, m_session.world->cameraMarkers(), m_session.world->cameraRange(),
                    PlayCameraMediator::cameraView(), 1.0f / TowerCamera::kStepRate);
                if (m_session.sim.soloCameras) {
                    m_cameras.followSeatCameras(everyone, 1.0f / TowerCamera::kStepRate);
                }
            }
        }
        m_dialogue.arrivalScrollOpened(m_session.sim.welcome.arrived(
            *m_session.device, m_dialogue.messages, m_session.services->strings,
            m_session.world->layout(), m_dialogue.sumner));
    }
}

std::optional<PlayOutcome> PlayPassageMediator::advancePortals(s32 ticks, f32 seconds,
                                                               const SessionInputs::Frame& inputs) {
    const std::vector<PortalVisitor> standing = m_party.portalVisitors(&inputs);

    if (GameOver::ready(m_party.players) && m_audio.narrationBacklog() <= 0.0) {
        m_session.sim.destination = LevelRef::tower();
        m_audio.stopCues();
        log::info("All players have fallen; back to the tower");
        return PlayOutcome::Travel;
    }
    const std::optional<usize> reached = m_travel.portals.update(ticks, seconds, standing);
    const CameraFrame ear = CameraFrame::of(m_cameras.presentedCamera());
    m_audio.updateExitFlame(m_travel.portals.flamePosition(standing), {ear.position, ear.right});
    const LevelInfo* level = m_session.world->level();
    const std::vector<s32> waiting = m_travel.portals.takeWaiting();
    for (const s32 index : waiting) {
        if (level == nullptr || level->bossType < 0) {
            m_hudLayer.postHelp(HelpMessages::kEveryoneToExit, static_cast<usize>(index));
        }
    }

    for (usize i = 0; i < m_party.players.size(); ++i) {
        const bool still = std::ranges::find(waiting, static_cast<s32>(i)) != waiting.end();
        if (m_party.players[i].exitWait.step(still, ticks)) {
            m_encounter.sayWithName(
                i, m_session.world->isTower() ? ExitWait::kTowerVoice : ExitWait::kVoice,
                ExitWait::kWait);
        }
    }
    if (const auto portal = reached; portal.has_value() && leaveBy(*portal)) {
        m_audio.updateExitFlame(std::nullopt, {});
        m_encounter.settleOpponentRewards();
        if (m_travel.portals.portal(*portal).secret) {
            m_session.sim.secretTravel = true;
            m_session.sim.secretReturnPosition =
                m_travel.portals.portal(*portal).departurePosition.value_or(
                    m_travel.portals.portal(*portal).position);
            m_travel.portals.consume(*portal);
            return PlayOutcome::Travel;
        }
        m_session.sim.leaving = true;
        m_travel.departure.begin(*m_session.device, m_combat.weapons.textures);
        m_audio.playNamed(PortalDeparture::kSound, PortalDeparture::kVolume);
    }
    return std::nullopt;
}

void PlayPassageMediator::suspendForChallenge() {
    m_output.endRecordedAudio();
    m_audio.suspend();

    if (m_session.sim.secretTravel) {
        m_audio.playNamed(PortalDeparture::kSound, PortalDeparture::kVolume);
    }
}
}
