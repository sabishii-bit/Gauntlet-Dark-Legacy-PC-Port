#pragma once

#include <optional>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/dreamcast/formats/LegendsDreamcastScene.h"
#include "expansions/dreamcast/level/LegendsDreamcastWorldMotion.h"
#include "game/level/ImportedTransporter.h"

namespace gdl::game {

class LegendsDreamcastTransporterAdapter {
public:
    static constexpr s32 kItemType = 11;

    static std::vector<ImportedTransporter>
    adapt(const formats::LegendsDreamcastScene& scene, s32 players,
          const std::optional<LegendsDreamcastWorldMotion>& movement);
};

} // namespace gdl::game
