#pragma once

#include <string>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/play/PlacementLine.h"

namespace gdl::game {

enum class PlacementWord : u8 { Placed, Travel, Pool, Limit, Lane, Stage, Form, Bounds, Name };

struct PlacementReport {
    PlacementWord word = PlacementWord::Placed;
    u8 count = 0;
    PlacementOrigin origin{};

    bool operator==(const PlacementReport& other) const = default;
};

struct PlacementNote {
    PackageId addon{};
    std::string entry{kNoText};
    std::string level{kNoText};
    PlacementWord word = PlacementWord::Placed;
    u8 placed = 0;
    u8 asked = 0;

    bool operator==(const PlacementNote& other) const = default;
};

} // namespace gdl::game
