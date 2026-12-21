#pragma once

#include <optional>
#include <string_view>

#include "engine/core/Types.h"

#include "expansions/n64/formats/LegendsN64Scene.h"
#include "expansions/shared/enemies/LegendsDeath.h"

namespace gdl::game {

class LegendsN64DeathAdapter {
public:
    static constexpr u16 kTemplateClass = 0x21;
    static constexpr std::string_view kSequence = "DETH";

    static std::optional<LegendsDeath> adapt(const formats::LegendsN64Fixture& fixture,
                                             s32 players);
};

} // namespace gdl::game
