#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"

#include <algorithm>

namespace gdl::game {

LegendsDreamcastCoinRoomStrategy::LegendsDreamcastCoinRoomStrategy(s32 room, s32 seconds, s32 coins)
    : m_room(room), m_seconds(std::max(seconds, 0)), m_placed(std::max(coins, 0)),
      m_left(m_placed) {}

s32 LegendsDreamcastCoinRoomStrategy::classOf(s32 room) {
    return room >= 1 && static_cast<usize>(room) <= kRoomClasses.size()
               ? kRoomClasses[static_cast<usize>(room - 1)]
               : -1;
}

u16 LegendsDreamcastCoinRoomStrategy::maskOf(s32 room) {
    constexpr s32 kFirstSecretClass = 8;
    const s32 cls = classOf(room);
    return cls >= kFirstSecretClass ? static_cast<u16>(1U << (cls - kFirstSecretClass)) : 0;
}

std::optional<u32> LegendsDreamcastCoinRoomStrategy::pickupSound(s32 player, s32 value) {
    if (player < 0 || player >= 4) {
        return std::nullopt;
    }
    s32 denomination = -1;
    switch (value) {
    case 50: denomination = 0; break;
    case 100: denomination = 1; break;
    case 500: denomination = 2; break;
    default: return std::nullopt;
    }
    return kPickupSounds + static_cast<u32>(3 * player + denomination);
}

bool LegendsDreamcastCoinRoomStrategy::counts(const LegendsPickup& pickup) {
    return !pickup.award && pickup.offer.kind == static_cast<s32>(ItemKind::Gold);
}

std::optional<LegendsDreamcastCoinRoomStrategy>
LegendsDreamcastCoinRoomStrategy::of(const LegendsDreamcastStage& stage,
                                     std::span<const LegendsPickup> pickups) {
    if (stage.world != kSecretWorld || !stage.coinSeconds || classOf(stage.stage + 1) < 0) {
        return std::nullopt;
    }
    const auto coins = std::ranges::count_if(pickups, &LegendsDreamcastCoinRoomStrategy::counts);
    return LegendsDreamcastCoinRoomStrategy{stage.stage + 1, *stage.coinSeconds,
                                            static_cast<s32>(coins)};
}

ImportedChallenge LegendsDreamcastCoinRoomStrategy::challenge() const {
    return {.rewardClass = classOf(m_room),
            .duration = static_cast<f32>(m_seconds) + kClockLead,
            .countsLevelStart = false};
}

void LegendsDreamcastCoinRoomStrategy::prepare(LegendsPickup& pickup) const {
    if (counts(pickup)) {
        pickup.takenWhenFull = true;
    }
}

LegendsCoinTaking LegendsDreamcastCoinRoomStrategy::take(const LegendsPickup& pickup, s32 player,
                                                         const CharacterSave& /*taker*/) {
    if (!counts(pickup) || m_left <= 0) {
        return {};
    }
    --m_left;
    LegendsCoinTaking taking;
    taking.count = ImportedCoinCount{classOf(m_room), m_placed - m_left, m_placed};
    taking.sound = pickupSound(player, pickup.offer.amount);
    if (m_left == 0) {
        taking.unlock = maskOf(m_room);
        taking.partyUnlock = true;
    }
    return taking;
}

std::vector<u32> LegendsDreamcastCoinRoomStrategy::cue(s32 second) const {
    std::vector<u32> sounds;
    if (second < 0) {
        return sounds;
    }
    sounds.push_back(second == 0 ? kTickEnd : second % 2 == 0 ? kTickEven : kTickOdd);
    if (second == kTimeWarning) {
        sounds.push_back(kTimeRunningOut);
    }
    return sounds;
}

} // namespace gdl::game
