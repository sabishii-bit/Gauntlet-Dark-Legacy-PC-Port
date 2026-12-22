#include "expansions/n64/level/LegendsN64CoinRoomStrategy.h"

#include <algorithm>
#include <utility>

#include "expansions/n64/formats/LegendsN64Portal.h"

namespace gdl::game {

LegendsN64CoinRoomStrategy::LegendsN64CoinRoomStrategy(u8 coin, s32 seconds, std::string exit)
    : m_coin(coin < kClasses.size() ? coin : 0), m_seconds(std::max(seconds, 0)),
      m_exit(std::move(exit)) {}

std::optional<u8> LegendsN64CoinRoomStrategy::coinOf(u32 identity) {
    if (identity < kFirstCoin || identity >= kFirstCoin + kClasses.size()) {
        return std::nullopt;
    }
    return static_cast<u8>(identity - kFirstCoin);
}

s32 LegendsN64CoinRoomStrategy::classOf(u8 coin) {
    return coin < kClasses.size() ? kClasses[coin] : -1;
}

u16 LegendsN64CoinRoomStrategy::maskOf(u8 coin) {
    return classUnlockMask(classOf(coin));
}

std::optional<LegendsN64CoinRoomStrategy>
LegendsN64CoinRoomStrategy::of(std::span<const u8> program, std::string_view map,
                               std::span<const LegendsPickup> pickups) {
    const auto seconds = formats::legendsN64CoinRoomSeconds(program, map);
    const auto coin = std::ranges::find_if(
        pickups, [](const LegendsPickup& pickup) { return pickup.coin.has_value(); });
    if (!seconds || coin == pickups.end()) {
        return std::nullopt;
    }
    auto exit = formats::legendsN64ExitDestination(program, 0, map);
    if (!exit) {
        return std::nullopt;
    }
    return LegendsN64CoinRoomStrategy{*coin->coin, *seconds, std::move(*exit)};
}

ImportedChallenge LegendsN64CoinRoomStrategy::challenge() const {
    return {.rewardClass = classOf(m_coin),
            .duration = static_cast<f32>(m_seconds),
            .countsLevelStart = true};
}

u16 LegendsN64CoinRoomStrategy::held(const CharacterSave& member) const {
    if (member.character < 0 || member.character >= kClassCount) {
        return 0;
    }
    const auto& coins = member.progress().legendsProgress(LegendsPlatform::N64).coins;
    u16 mask = 0;
    for (usize coin = 0; coin < coins.size() && coin < kClasses.size(); ++coin) {
        if (coins[coin] >= LegendsProgress::kCoinLimit) {
            mask |= maskOf(static_cast<u8>(coin));
        }
    }
    return mask;
}

bool LegendsN64CoinRoomStrategy::refuses(const LegendsPickup& pickup,
                                         const CharacterSave& taker) const {
    return pickup.coin && *pickup.coin < kClasses.size() && taker.character >= 0 &&
           taker.character < kClassCount &&
           taker.progress().legendsProgress(LegendsPlatform::N64).coins[*pickup.coin] >=
               LegendsProgress::kCoinLimit;
}

LegendsCoinTaking LegendsN64CoinRoomStrategy::take(const LegendsPickup& pickup, s32 /*player*/,
                                                   const CharacterSave& taker) {
    if (!pickup.coin || *pickup.coin >= kClasses.size() || taker.character < 0 ||
        taker.character >= kClassCount) {
        return {};
    }
    const s32 count = taker.progress().legendsProgress(LegendsPlatform::N64).coins[*pickup.coin];
    LegendsCoinTaking taking;
    taking.count = ImportedCoinCount{classOf(*pickup.coin), count, LegendsProgress::kCoinLimit};
    taking.sound = kCoinSound;
    if (count == LegendsProgress::kCoinLimit) {
        taking.unlock = maskOf(*pickup.coin);
    }
    return taking;
}

} // namespace gdl::game
