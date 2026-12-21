#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/dreamcast/level/LegendsDreamcastPortals.h"
#include "expansions/shared/level/LegendsCoinRoomStrategy.h"
#include "game/characters/ClassData.h"

namespace gdl::game {

class LegendsDreamcastCoinRoomStrategy final : public LegendsCoinRoomStrategy {
public:
    static constexpr s32 kSecretWorld = 12;
    static constexpr std::array<s32, 5> kRoomClasses{kJackalClass, kTigressClass, kFalconessClass,
                                                     kMinotaurClass, kSumnerClass};
    static constexpr f32 kClockLead = 0.99f;
    static constexpr s32 kTimeWarning = 8;
    static constexpr u32 kTickEven = 0x13;
    static constexpr u32 kTickOdd = 0x14;
    static constexpr u32 kTickEnd = 0x15;
    static constexpr u32 kTimeRunningOut = 0x10023;
    static constexpr u32 kPickupSounds = 0x2f0000;

    LegendsDreamcastCoinRoomStrategy(s32 room, s32 seconds, s32 coins);

    static s32 classOf(s32 room);
    static u16 maskOf(s32 room);
    static std::optional<u32> pickupSound(s32 player, s32 value);
    static bool counts(const LegendsPickup& pickup);
    static std::optional<LegendsDreamcastCoinRoomStrategy>
    of(const LegendsDreamcastStage& stage, std::span<const LegendsPickup> pickups);

    ImportedChallenge challenge() const override;
    u16 unlockable() const override { return maskOf(m_room); }
    u16 held(const CharacterSave& /*member*/) const override { return 0; }
    void prepare(LegendsPickup& pickup) const override;
    LegendsCoinTaking take(const LegendsPickup& pickup, s32 player,
                           const CharacterSave& taker) override;
    std::vector<u32> cue(s32 second) const override;
    std::optional<std::string> exit() const override { return std::nullopt; }
    s32 coinsLeft() const { return m_left; }

private:
    s32 m_room = 0;
    s32 m_seconds = 0;
    s32 m_placed = 0;
    s32 m_left = 0;
};

} // namespace gdl::game
