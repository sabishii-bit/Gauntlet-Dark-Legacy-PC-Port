#include <memory>
#include <utility>

#include "engine/core/Log.h"
#include "engine/platform/Paths.h"

#include "expansions/shared/scenes/LegendsLevel.h"
#include "game/app/Gauntlet.h"

namespace gdl::game {

void Gauntlet::endLegendsVisit() {
    m_legendsOrigin.reset();
    m_legendsCoinRoomSource.drop();
    m_legendsEntryParty.clear();
    m_legendsTowerParty.clear();
    if (m_legendsSounds) {
        m_legendsSounds->stopAll();
        m_legendsSounds.reset();
    }
}

bool Gauntlet::returnFromLegendsCoinRoom() {
    const auto* room = dynamic_cast<const LegendsLevel*>(m_play->world.imported());
    if (!m_legendsCoinRoomSource.holds() || room == nullptr || !room->returnsFromCoinRoom()) {
        return false;
    }
    const auto party = m_play->scene.party();
    renderDevice().waitIdle();
    m_play->scene.suspendForImportedLevel();
    m_legendsCoinRoomSource.resume(m_play);
    auto* source = dynamic_cast<LegendsLevel*>(m_play->world.imported());
    const auto entry = source != nullptr ? source->leaveSecretEntry() : std::nullopt;
    m_play->scene.recoverImportedDeparture();
    const auto* anchor = !party.empty() ? m_play->scene.actor(party.front().player) : nullptr;
    if (entry) {
        m_play->scene.returnFromImportedChallenge(
            party, {.position = entry->position, .leader = entry->player, .yaw = entry->yaw});
    } else if (anchor != nullptr) {
        m_play->scene.returnFromImportedChallenge(party, {.position = anchor->position()});
    }
    if (m_legendsSounds) {
        m_legendsSounds->stopAll();
        m_legendsSounds.reset();
    }
    m_play->scene.releaseSounds();
    if (source != nullptr) {
        startLegendsMusic(source->directory(), source->platform(), m_console);
    }
    for (s32 seat = 0; seat < PlayScene::kPlayerCount; ++seat) {
        m_play->scene.setCheats(seat, m_consoleCheats[static_cast<usize>(seat)]);
    }
    m_sounds->setCategoryScale(SoundCategory::Music, m_musicDuck.level());
    m_sounds->setCategoryScale(SoundCategory::Effects, 1);
    resetPlayInput();
    log::info("Returning from the coin room to {}",
              source != nullptr ? paths::utf8(source->directory().filename()) : std::string{});
    return true;
}

} // namespace gdl::game
