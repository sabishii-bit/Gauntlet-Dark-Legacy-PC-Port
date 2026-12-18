#include "game/scenes/play/PlaySessionContext.h"

#include <algorithm>

#include "engine/core/Types.h"

namespace gdl::game {
s32 PlaySessionContext::partyCount(s32 present) const {
    return m_sim.partyCountOverride.has_value()
               ? std::clamp(*m_sim.partyCountOverride, 1, PlaySessionContext::kPlayerCount)
               : present;
}

const ConsoleCheats& PlaySessionContext::cheats(s32 player) const {
    static constexpr ConsoleCheats kNone{};
    return player < 0 || player >= PlaySessionContext::kPlayerCount
               ? kNone
               : m_sim.cheats[static_cast<usize>(player)];
}

void PlaySessionContext::beginWelcome(const PlayOptions& options,
                                      std::span<const PartyMember> party) {
    auto& world = *m_world;
    m_levelBeaten = world.isTower() ? options.beaten : std::nullopt;
    m_sim.welcome.open(world,
                       world.isTower() && options.welcome.value_or(TowerWelcome::freshParty(party)),
                       m_levelBeaten,
                       world.isTower() && options.gatewayScroll &&
                           TowerWelcome::owesGateways(party, m_links.gateways));
}
void PlaySessionContext::setCheats(s32 seat, const ConsoleCheats& cheats) {
    if (seat >= 0 && seat < kPlayerCount) {
        m_sim.cheats[static_cast<usize>(seat)] = cheats;
    }
}
void PlaySessionContext::openAccess(std::span<const PartyMember> party) {
    m_sim.towerAccess = m_world->isTower() ? TowerAccess{party} : TowerAccess{};
}
bool PlaySessionContext::towerNoticeDue(f32 seconds) {
    constexpr f32 kDelay = 3.0f;
    m_sim.towerNoticeSeconds += seconds;
    return m_sim.towerNoticeSeconds >= kDelay;
}
void PlaySessionContext::requestTravel(const ConsoleTravelRequest& request,
                                       const PlayerActor* owner) {
    m_sim.consoleTravel = request;
    m_sim.destination = request.destination;
    m_sim.secretTravel = request.destination.isSecret();
    if (m_sim.secretTravel && owner) {
        m_sim.secretReturnPosition = owner->position();
    }
}
void PlaySessionContext::invalidateSnapshots() {
    if (m_world && m_world->imported()) {
        m_world->imported()->stopSounds();
    }
    ++m_openGeneration;
}
void PlaySessionContext::disconnect() {
    if (m_links.haptics) {
        m_links.haptics->stopRumble();
    }
    m_links = {};
    m_presentedCanvas.reset();
}
void PlaySessionContext::clearChallenge() {
    m_sim.runeMeter.clear();
    m_sim.runeItem.reset();
    m_sim.challenge.clear();
    m_sim.secretTravel = false;
    m_sim.shake.clear();
}
void PlaySessionContext::clearConsole() {
    m_sim.cheats = {};
    m_sim.consoleTravel.reset();
    m_sim.consoleSpawns = 0;
}
void PlaySessionContext::clearClocks() {
    beginFrame();
    m_sim.playSeconds = 0;
    restartTowerNotice();
}
void PlaySessionContext::clearWelcome() {
    m_sim.welcome.clear();
    m_levelBeaten.reset();
    m_sim.dimmer.reset();
    if (m_world) {
        m_world->setAmbientOffset(0.0f);
    }
    m_sim.gameOver.clear();
}
void PlaySessionContext::resetSeats() {
    m_localSeats = 0xF;
    m_sim.soloCameras = false;
    m_sim.liveHints = false;
    m_sim.towerShopRows = 0;
}
void PlaySessionContext::close() {
    m_world = nullptr;
    m_device = nullptr;
    m_open = false;
}
}
