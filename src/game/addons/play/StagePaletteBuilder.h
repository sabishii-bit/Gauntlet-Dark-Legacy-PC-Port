#pragma once

#include <vector>

#include "game/addons/play/StageScheduleBuilder.h"

namespace gdl::game {

class StagePaletteBuilder {
public:
    static std::vector<StagePaletteRow> build(const StageSchedule& schedule);
};

} // namespace gdl::game
