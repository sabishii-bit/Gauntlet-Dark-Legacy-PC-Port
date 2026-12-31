#pragma once

#include <optional>

#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementPoseAdapter.h"
#include "game/console/SpawnRequest.h"
#include "game/rollback/ConsoleAction.h"

namespace gdl::game {

class PlacementLineAdapter {
public:
    struct Reading {
        PlacementOrigin origin{};
        PlacementPose pose{};
        std::optional<SpawnRequest> thing = std::nullopt;
    };

    static std::optional<Reading> read(const ConsoleAction& action);
};

} // namespace gdl::game
