#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/shared/level/LegendsItems.h"
#include "game/characters/CharacterSave.h"
#include "game/level/ImportedChallenge.h"

namespace gdl::game {

struct LegendsCoinTaking {
    std::optional<ImportedCoinCount> count;
    u16 unlock = 0;
    std::optional<u32> sound;
    std::string_view help;
    bool operator==(const LegendsCoinTaking&) const = default;
};

class LegendsCoinRoomStrategy {
public:
    virtual ~LegendsCoinRoomStrategy() = default;
    virtual ImportedChallenge challenge() const = 0;
    virtual u16 unlockable() const = 0;
    virtual u16 held(const CharacterSave& member) const = 0;
    virtual void prepare(LegendsPickup& pickup) const = 0;
    virtual LegendsCoinTaking take(const LegendsPickup& pickup, s32 player,
                                   const CharacterSave& taker) = 0;
    virtual std::vector<u32> cue(s32 second) const = 0;
    virtual std::optional<std::string> exit() const = 0;
    virtual std::string_view openingVoice() const = 0;
    virtual bool refuses(const LegendsPickup& pickup, const CharacterSave& taker) const = 0;
};

} // namespace gdl::game
