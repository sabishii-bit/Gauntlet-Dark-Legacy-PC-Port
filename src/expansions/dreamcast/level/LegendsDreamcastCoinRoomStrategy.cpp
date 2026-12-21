#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"

#include <algorithm>

#include "expansions/shared/level/LegendsPortalVisitor.h"

namespace gdl::game {

LegendsDreamcastCoinRoomStrategy::LegendsDreamcastCoinRoomStrategy(s32 seconds, s32 coins,
                                                                   bool stuns)
    : m_seconds(std::max(seconds, 0)), m_placed(std::max(coins, 0)), m_left(m_placed),
      m_stuns(stuns) {}

std::optional<u32> LegendsDreamcastCoinRoomStrategy::pickupSound(s32 player, s32 value) {
    if (player < 0 || player >= LegendsPortalVisitor::kSeats) {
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
    if (stage.world != kSecretWorld || !stage.coinSeconds) {
        return std::nullopt;
    }
    const auto coins = std::ranges::count_if(pickups, &LegendsDreamcastCoinRoomStrategy::counts);
    return LegendsDreamcastCoinRoomStrategy{*stage.coinSeconds, static_cast<s32>(coins),
                                            stage.stuns};
}

ImportedChallenge LegendsDreamcastCoinRoomStrategy::challenge() const {
    return {.rewardClass = -1,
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
    taking.count = ImportedCoinCount{-1, m_placed - m_left, m_placed};
    taking.sound = pickupSound(player, pickup.offer.amount);
    if (m_left == 0) {
        taking.help = kAllGoldText;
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
