#include <algorithm>
#include <memory>
#include <utility>

#include "engine/platform/Paths.h"

#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"
#include "expansions/n64/formats/LegendsN64Portal.h"
#include "expansions/n64/level/LegendsN64CoinRoomStrategy.h"
#include "expansions/n64/menu/LegendsDialogue.h"
#include "expansions/shared/level/LegendsItems.h"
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
    if (!m_destination) {
        m_destination = m_coinRoomReturn;
    }
    return m_destination.has_value();
}

std::vector<ImportedClassUnlock> LegendsLevel::takeClassUnlocks() {
    return std::exchange(m_classUnlocks, {});
}

u16 LegendsLevel::heldClasses(const CharacterSave& save) const {
    if (m_secretClasses) {
        return LegendsDreamcastSecretClassStrategy::earnedBy(save);
    }
    return m_coinRoom ? m_coinRoom->held(save) : 0;
}

bool LegendsLevel::mayUnlockClasses() const {
    return (m_coinRoom != nullptr && m_coinRoom->unlockable() != 0) ||
           (m_secretClasses && m_secretClasses->mayUnlock());
}

bool LegendsLevel::entersCoinRoom() const {
    if (!m_destination) {
        return false;
    }
    return platform() == LegendsPlatform::N64 ? formats::legendsN64CoinRoom(*m_destination)
                                              : m_secretEntry.has_value();
}

bool LegendsLevel::returnsFromCoinRoom() const {
    return m_destination && m_coinRoomReturn && *m_destination == *m_coinRoomReturn;
}

std::optional<LegendsSecretEntry> LegendsLevel::leaveSecretEntry() {
    return std::exchange(m_secretEntry, std::nullopt);
}

std::optional<std::string>
LegendsLevel::touchSecretIcons(std::span<PlayerActor*> players,
                               std::span<const LegendsPortalVisitor> visitors) {
    m_secretEntry = m_world.adapter()->touchSecretIcons(visitors);
    if (!m_secretEntry) {
        return std::nullopt;
    }
    for (const auto* actor : players) {
        if (actor != nullptr && actor->player() == m_secretEntry->player) {
            m_secretEntry->yaw = actor->yaw();
        }
    }
    return m_secretEntry->map;
}

void LegendsLevel::unlockHeldClasses(std::span<PlayerActor* const> party) {
    for (const auto* member : party) {
        if (m_secretClasses && member != nullptr) {
            if (const auto unlock = m_secretClasses->observe(member->player(), member->save())) {
                m_classUnlocks.push_back(*unlock);
            }
        }
    }
    if (!m_coinRoom) {
        return;
    }
    for (const auto* member : party) {
        if (member == nullptr || member->player() < 0 ||
            member->player() >= LegendsPortalVisitor::kSeats) {
            continue;
        }
        const auto seat = static_cast<usize>(member->player());
        if (m_heldClassesGranted.test(seat)) {
            continue;
        }
        m_heldClassesGranted.set(seat);
        if (const u16 mask = m_coinRoom->held(member->save()); mask != 0) {
            m_classUnlocks.push_back({member->player(), mask});
        }
    }
}

void LegendsLevel::startCoinRoom() {
    if (m_coinRoom && !std::exchange(m_coinRoomStarted, true)) {
        m_openingVoice = m_coinRoom->openingVoice();
    }
}

bool LegendsLevel::adviseCarryLimit(std::span<PlayerActor* const> players) {
    const auto& text = m_speech.carryLimitAdvice();
    if (!m_coinRoom || !text) {
        return false;
    }
    for (const auto* actor : players) {
        if (actor == nullptr ||
            std::ranges::none_of(adapter().pickups(), [&](const LegendsPickup& pickup) {
                return m_coinRoom->refuses(pickup, actor->save()) &&
                       touchesLegendsPickup(pickup, actor->followPoint(), actor->reach(),
                                            actor->height() * .5f);
            })) {
            continue;
        }
        if (!m_advice->admitCarryLimit()) {
            return false;
        }
        m_pickups.push_back({.player = actor->player(),
                             .offer = {},
                             .name = {},
                             .taking = {},
                             .scrollPages = {*text},
                             .helpText = {},
                             .scrollStyle = LegendsDialogue::advice(actor->save().color)});
        return true;
    }
    return false;
}

void LegendsLevel::takeCoin(const LegendsPickup& pickup, ImportedPickup& receipt,
                            const PlayerActor& taker) {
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
    if (coin.unlock != 0) {
        m_classUnlocks.push_back({taker.player(), coin.unlock});
    }
    if (!coin.help.empty() && m_advice->admitGoldFound(paths::utf8(m_directory.filename()))) {
        receipt.helpText = coin.help;
    }
}

} // namespace gdl::game
