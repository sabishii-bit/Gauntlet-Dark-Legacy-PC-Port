#include "game/scenes/play/PlayTravelState.h"

#include <algorithm>

#include "engine/core/Types.h"

#include "game/party/PartyTeleport.h"

namespace gdl::game {
bool PlayTravelState::cinematicBars() const {
    return m_session.sim.welcome.cutting() ||
           (ceremonies.promotion().active() && !ceremoniesWaiting()) || relicCeremonyOn() ||
           m_session.sim.switchCutscene.showing();
}

bool PlayTravelState::canPause(s32 player) const {
    return m_session.open && !m_session.sim.leaving && !m_dialogue.gatewayDeparture.active() &&
           !m_session.sim.gameOver.active() && !m_session.sim.switchCutscene.active() &&
           (m_session.world->imported() == nullptr || !m_dialogue.sumnerVisit.active()) &&
           !m_dialogue.messages.active() && !ceremonies.promotion().active() &&
           !ceremonies.relics().active() && m_party.actor(player) != nullptr &&
           !m_party.fallen(player);
}

bool PlayTravelState::canJoin(s32 player) const {
    return m_session.open && m_session.world != nullptr && m_session.world->isTower() &&
           m_party.actor(player) == nullptr &&
           m_party.players.size() < static_cast<usize>(PlaySessionState::kPlayerCount) &&
           !m_session.sim.leaving && !m_dialogue.gatewayDeparture.active() &&
           !m_session.sim.gameOver.active() && !m_session.sim.switchCutscene.active() &&
           !spawning() && !m_dialogue.messages.active() && !m_dialogue.sumnerVisit.active() &&
           !m_session.sim.welcome.cutting() && !ceremonies.promotion().active() &&
           !relicCeremonyOn();
}

bool PlayTravelState::ceremoniesWaiting() const {
    return spawning() || m_dialogue.messages.active();
}

bool PlayTravelState::importedScriptHolds() const {
    const auto* imported = m_session.world != nullptr ? m_session.world->imported() : nullptr;
    return imported != nullptr && !imported->opponentsReady();
}

bool PlayTravelState::relicCeremonyOn() const {
    return ceremonies.relics().active() && !ceremoniesWaiting() &&
           (!ceremonies.promotion().active() || relicsLead()) &&
           m_session.sim.welcome.intro() != TowerWelcome::Intro::Crystal;
}

bool PlayTravelState::relicsLead() const {
    return ceremonies.relics().phase() == TowerRelics::Phase::Reveal;
}

TowerCeremonies::Scene PlayTravelState::ceremonyScene() {
    return {*m_session.device,
            *m_session.world,
            m_party.players,
            m_audio,
            m_combat.effects,
            m_combat.weapons,
            m_session.services->unpackedRoot};
}

bool PlayTravelState::advanceGatewayDeparture(s32 ticks) {
    if (!m_dialogue.gatewayDeparture.holding()) {
        return false;
    }
    const GatewayDeparture::Step step = m_dialogue.gatewayDeparture.update(ticks);
    if (step.sparkle && m_session.device != nullptr) {
        PartyTeleport::sparkle(*m_session.device, m_combat.effects, m_combat.weapons,
                               m_party.players);
    }
    if (step.leave) {
        m_session.sim.destination = {};
        m_session.sim.leaving = true;
        transition.comeUp();
    }
    return true;
}

bool PlayTravelState::cancelGatewayDeparture() {
    if (!m_session.open || !m_dialogue.gatewayDeparture.active()) {
        return false;
    }
    if (m_dialogue.gatewayDeparture.departed()) {
        m_session.sim.leaving = false;
        m_session.sim.destination = {};
        transition.clearAway();
    }
    m_dialogue.gatewayDeparture.cancel();
    return true;
}

bool PlayTravelState::importedOpening() const {
    const auto* imported = m_session.world ? m_session.world->imported() : nullptr;
    return imported != nullptr &&
           (spawning() || !imported->opponentsReady() ||
            std::ranges::any_of(m_party.players, [](const PlayerRuntime& player) {
                return !player.departed && player.life == PlayerLife::Standing && player.figure &&
                       player.figure->animator().entering();
            }));
}
}
