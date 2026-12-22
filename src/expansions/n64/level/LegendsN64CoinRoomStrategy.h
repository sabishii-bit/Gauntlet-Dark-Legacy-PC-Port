#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/shared/level/LegendsCoinRoomStrategy.h"
#include "game/characters/ClassData.h"

namespace gdl::game {

class LegendsN64CoinRoomStrategy final : public LegendsCoinRoomStrategy {
public:
    static constexpr u32 kFirstCoin = 0x1a1;
    static constexpr u8 kCoinKind = 0x27;
    static constexpr u32 kCoinSound = 0x5d;
    static constexpr std::array<s32, 5> kClasses{kMinotaurClass, kFalconessClass, kJackalClass,
                                                 kTigressClass, kSumnerClass};

    LegendsN64CoinRoomStrategy(u8 coin, s32 seconds, std::string exit);

    static std::optional<u8> coinOf(u32 identity);
    static s32 classOf(u8 coin);
    static u16 maskOf(u8 coin);
    static std::optional<LegendsN64CoinRoomStrategy>
    of(std::span<const u8> program, std::string_view map, std::span<const LegendsPickup> pickups);

    ImportedChallenge challenge() const override;
    u16 unlockable() const override { return maskOf(m_coin); }
    u16 held(const CharacterSave& member) const override;
    void prepare(LegendsPickup& /*pickup*/) const override {}
    LegendsCoinTaking take(const LegendsPickup& pickup, s32 player,
                           const CharacterSave& taker) override;
    std::vector<u32> cue(s32 /*second*/) const override { return {}; }
    std::optional<std::string> exit() const override { return m_exit; }
    std::string_view openingVoice() const override { return {}; }
    bool refuses(const LegendsPickup& pickup, const CharacterSave& taker) const override;

private:
    u8 m_coin = 0;
    s32 m_seconds = 0;
    std::string m_exit;
};

} // namespace gdl::game
