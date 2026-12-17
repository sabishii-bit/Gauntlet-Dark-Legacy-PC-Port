#include "game/scenes/play/PlayPortalMediator.h"

#include <algorithm>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

namespace gdl::game {
bool PlayPortalMediator::leaveBy(usize portal) {
    const ExitPortals::Portal& exit = m_travel.portals().portal(portal);
    if (ExitPortals::returnsToTower(m_session.world()->ref(), exit)) {
        m_session.planDestination(LevelRef::tower());
        log::info("Portal {}: back to the tower", exit.tag);
        return true;
    }
    const bool reachable =
        exit.destination.has_value() &&
        LevelCatalog::unpacked(m_session.services().unpackedRoot, *exit.destination);
    if (reachable) {
        m_session.planDestination(*exit.destination);
        log::info("Portal {}: on to {} ({})", exit.tag, m_session.destination().name,
                  m_session.destination().title);
        return true;
    }
    if (m_session.refusedPortal() != static_cast<s32>(portal)) {
        m_session.refusePortal(static_cast<s32>(portal));
        log::warn("Portal {}: its level is not unpacked; unpack it with gdlunpack --only "
                  "<level> (and its realm's items)",
                  exit.tag);
    }
    return false;
}

std::optional<PlayOutcome> PlayPortalMediator::advancePortals(s32 ticks, f32 seconds,
                                                              const SessionInputs::Frame& inputs) {
    const std::vector<PortalVisitor> standing = m_party.portalVisitors(&inputs);

    if (GameOver::ready(m_party.simulation()) && m_audio.narrationBacklog() <= 0.0) {
        m_session.planDestination(LevelRef::tower());
        m_audio.stopCues();
        log::info("All players have fallen; back to the tower");
        return PlayOutcome::Travel;
    }
    const std::optional<usize> reached = m_travel.portals().update(ticks, seconds, standing);
    const CameraFrame ear = CameraFrame::of(m_cameras.presentedCamera());
    m_audio.updateExitFlame(m_travel.portals().flamePosition(standing), {ear.position, ear.right});
    const LevelInfo* level = m_session.world()->level();
    const std::vector<s32> waiting = m_travel.portals().takeWaiting();
    for (const s32 index : waiting) {
        if (level == nullptr || level->bossType < 0) {
            m_hudLayer.postHelp(HelpMessages::kEveryoneToExit, static_cast<usize>(index));
        }
    }

    for (usize i = 0; i < m_party.size(); ++i) {
        const bool still = std::ranges::find(waiting, static_cast<s32>(i)) != waiting.end();
        if (m_party.simulation()[i].exitWait.step(still, ticks)) {
            m_encounter.sayWithName(
                i, m_session.world()->isTower() ? ExitWait::kTowerVoice : ExitWait::kVoice,
                ExitWait::kWait);
        }
    }
    if (const auto portal = reached; portal.has_value() && leaveBy(*portal)) {
        m_audio.updateExitFlame(std::nullopt, {});
        m_encounter.settleOpponentRewards();
        if (m_travel.portals().portal(*portal).secret) {
            m_session.enterSecret(m_travel.portals().portal(*portal).departurePosition.value_or(
                m_travel.portals().portal(*portal).position));
            m_travel.portals().consume(*portal);
            return PlayOutcome::Travel;
        }
        m_session.depart();
        m_travel.beginDeparture();
        m_audio.playNamed(PortalDeparture::kSound, PortalDeparture::kVolume);
    }
    return std::nullopt;
}

void PlayPortalMediator::suspendForChallenge() {
    m_output.endRecordedAudio();
    m_audio.suspend();

    if (m_session.secretTravel()) {
        m_audio.playNamed(PortalDeparture::kSound, PortalDeparture::kVolume);
    }
}
}
