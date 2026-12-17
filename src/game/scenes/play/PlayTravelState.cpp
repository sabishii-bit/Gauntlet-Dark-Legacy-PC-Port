#include "game/scenes/play/PlayTravelState.h"

#include <algorithm>

#include "engine/core/Types.h"

#include "game/party/PartyTeleport.h"

namespace gdl::game {
bool PlayTravelState::cinematicBars() const {
    return m_session.welcome().cutting() ||
           (ceremonies.promotion().active() && !ceremoniesWaiting()) || relicCeremonyOn() ||
           m_session.switchCutscene().showing();
}

bool PlayTravelState::canPause(s32 player) const {
    return m_session.isOpen() && !m_session.leaving() && !m_dialogue.gatewayDeparture.active() &&
           !m_session.gameOver().active() && !m_session.switchCutscene().active() &&
           (m_session.world()->imported() == nullptr || !m_dialogue.sumnerVisit.active()) &&
           !m_dialogue.messages.active() && !ceremonies.promotion().active() &&
           !ceremonies.relics().active() && m_party.actor(player) != nullptr &&
           !m_party.fallen(player);
}

bool PlayTravelState::canJoin(s32 player) const {
    return m_session.isOpen() && m_session.world() != nullptr && m_session.world()->isTower() &&
           m_party.actor(player) == nullptr &&
           m_party.size() < static_cast<usize>(PlaySessionContext::kPlayerCount) &&
           !m_session.leaving() && !m_dialogue.gatewayDeparture.active() &&
           !m_session.gameOver().active() && !m_session.switchCutscene().active() && !spawning() &&
           !m_dialogue.messages.active() && !m_dialogue.sumnerVisit.active() &&
           !m_session.welcome().cutting() && !ceremonies.promotion().active() && !relicCeremonyOn();
}

bool PlayTravelState::ceremoniesWaiting() const {
    return spawning() || m_dialogue.messages.active();
}

bool PlayTravelState::importedScriptHolds() const {
    const auto* imported = m_session.world() != nullptr ? m_session.world()->imported() : nullptr;
    return imported != nullptr && !imported->opponentsReady();
}

bool PlayTravelState::relicCeremonyOn() const {
    return ceremonies.relics().active() && !ceremoniesWaiting() &&
           (!ceremonies.promotion().active() || relicsLead()) &&
           m_session.welcome().intro() != TowerWelcome::Intro::Crystal;
}

bool PlayTravelState::relicsLead() const {
    return ceremonies.relics().phase() == TowerRelics::Phase::Reveal;
}

TowerCeremonies::Scene PlayTravelState::ceremonyScene() {
    return {*m_session.device(),
            *m_session.world(),
            m_party.simulation(),
            m_audio,
            m_combat.effects,
            m_combat.weapons,
            m_session.services().unpackedRoot};
}

bool PlayTravelState::advanceGatewayDeparture(s32 ticks) {
    if (!m_dialogue.gatewayDeparture.holding()) {
        return false;
    }
    const GatewayDeparture::Step step = m_dialogue.gatewayDeparture.update(ticks);
    if (step.sparkle && m_session.device() != nullptr) {
        PartyTeleport::sparkle(*m_session.device(), m_combat.effects, m_combat.weapons,
                               m_party.simulation());
    }
    if (step.leave) {
        m_session.planDestination({});
        m_session.depart();
        transition.comeUp();
    }
    return true;
}

bool PlayTravelState::cancelGatewayDeparture() {
    if (!m_session.isOpen() || !m_dialogue.gatewayDeparture.active()) {
        return false;
    }
    if (m_dialogue.gatewayDeparture.departed()) {
        m_session.cancelDeparture();
        transition.clearAway();
    }
    m_dialogue.gatewayDeparture.cancel();
    return true;
}

bool PlayTravelState::importedOpening() const {
    const auto* imported = m_session.world() ? m_session.world()->imported() : nullptr;
    return imported != nullptr &&
           (spawning() || !imported->opponentsReady() ||
            std::ranges::any_of(m_party.simulation(), [](const PlayerRuntime& player) {
                return !player.departed && player.life == PlayerLife::Standing && player.figure &&
                       player.figure->animator().entering();
            }));
}
}
