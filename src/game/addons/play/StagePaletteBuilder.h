#pragma once

#include <string_view>
#include <vector>

#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/StageScheduleBuilder.h"

namespace gdl::game {

class StagePaletteBuilder {
public:
    static std::vector<StagePaletteRow> build(const AddonPlaySet& set, std::string_view stage);
};

} // namespace gdl::game
