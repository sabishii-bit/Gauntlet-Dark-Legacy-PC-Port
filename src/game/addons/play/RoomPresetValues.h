#pragma once

#include <optional>

#include "engine/core/Types.h"

namespace gdl::game {

struct RoomPresetValues {
    std::optional<u8> difficulty = std::nullopt;
    std::optional<u8> camera = std::nullopt;
    std::optional<u8> friendlyFire = std::nullopt;
    std::optional<bool> autoMelee = std::nullopt;
    std::optional<bool> autoActivate = std::nullopt;
    std::optional<bool> expandedShop = std::nullopt;
    std::optional<bool> autoAim = std::nullopt;

    bool operator==(const RoomPresetValues& other) const = default;
};

} // namespace gdl::game
