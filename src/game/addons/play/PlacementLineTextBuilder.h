#pragma once

#include <optional>
#include <string>

#include "game/addons/play/PlacementLine.h"

namespace gdl::game {

class PlacementLineTextBuilder {
public:
    static std::optional<std::string> build(const PlacementLine& line);
};

} // namespace gdl::game
