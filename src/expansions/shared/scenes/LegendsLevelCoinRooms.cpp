#include <memory>
#include <utility>

#include "engine/platform/Paths.h"

#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"
#include "expansions/n64/formats/LegendsN64Portal.h"
#include "expansions/n64/level/LegendsN64CoinRoomStrategy.h"
#include "expansions/shared/scenes/LegendsLevel.h"

namespace gdl::game {

void LegendsLevel::openCoinRoom(std::span<const u8> program) {
    const auto map = paths::utf8(m_directory.filename());
    if (platform() == LegendsPlatform::N64) {
        if (auto room = LegendsN64CoinRoomStrategy::of(program, map, adapter().pickups())) {
            m_coinRoom = std::make_unique<LegendsN64CoinRoomStrategy>(std::move(*room));
        }
    } else if (const auto* stage = adapter().dreamcastStage(map)) {
        if (auto room = LegendsDreamcastCoinRoomStrategy::of(*stage, adapter().pickups())) {
            m_coinRoom = std::make_unique<LegendsDreamcastCoinRoomStrategy>(std::move(*room));
        }
    }
    if (m_coinRoom) {
        m_world.adapter()->prepareCoinRoom(*m_coinRoom);
    }
}

std::optional<ImportedChallenge> LegendsLevel::challenge() const {
    return m_coinRoom ? std::optional{m_coinRoom->challenge()} : std::nullopt;
}

bool LegendsLevel::playChallengeCue(s32 second) {
    if (!m_coinRoom) {
        return false;
    }
    for (const u32 token : m_coinRoom->cue(second)) {
        m_opponentSounds.push_back(token);
    }
    return true;
}

bool LegendsLevel::endChallenge() {
    if (!m_coinRoom) {
        return false;
    }
    if (!m_destination) {
        m_destination = m_coinRoom->exit();
    }
    return m_destination.has_value();
}

std::vector<ImportedClassUnlock> LegendsLevel::takeClassUnlocks() {
    return std::exchange(m_classUnlocks, {});
}

bool LegendsLevel::mayUnlockClasses() const {
    return m_coinRoom != nullptr && m_coinRoom->unlockable() != 0;
}

bool LegendsLevel::entersCoinRoom() const {
    return m_destination && platform() == LegendsPlatform::N64 &&
           formats::legendsN64CoinRoom(*m_destination);
}

void LegendsLevel::takeCoin(const LegendsPickup& pickup, ImportedPickup& receipt,
                            const PlayerActor& taker, std::span<PlayerActor* const> party) {
    if (!m_coinRoom) {
        return;
    }
    const auto coin = m_coinRoom->take(pickup, taker.player(), taker.save());
    if (!coin.count && !coin.sound && coin.unlock == 0) {
        return;
    }
    receipt.coinCount = coin.count;
    receipt.offer = {};
    receipt.taking.sound = {};
    if (coin.sound) {
        m_opponentSounds.push_back(*coin.sound);
    }
    if (coin.unlock == 0) {
        return;
    }
    if (!coin.partyUnlock) {
        m_classUnlocks.push_back({taker.player(), coin.unlock});
        return;
    }
    for (const auto* member : party) {
        if (member != nullptr) {
            m_classUnlocks.push_back({member->player(), coin.unlock});
        }
    }
}

} // namespace gdl::game
