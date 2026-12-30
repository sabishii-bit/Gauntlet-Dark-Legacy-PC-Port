#pragma once

#include <array>
#include <string>
#include <string_view>

#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl::game {

struct PlacementLineBounds {
    static constexpr usize kLongestName = PackageLimits::kLongestReferenceObject;
    static constexpr usize kLongestMap = PackageLimits::kLongestLevelName;
    static constexpr u8 kGreatestTier = 3;
    static constexpr u8 kGreatestCount = 20;
    static constexpr std::array<std::string_view, 3> kGargoyleForms{"EAGL", "LION", "SERP"};
};

enum class PlacementThing : u8 { Enemy, Golem, General, Gargoyle, Generator, Item, Object };

struct PlacementOrigin {
    u8 addon = 0;
    u16 source = 0;
    u16 serial = 0;

    bool operator==(const PlacementOrigin& other) const = default;
};

struct PlacementLine {
    PlacementThing thing = PlacementThing::Enemy;
    std::string name{kNoText};
    u8 tier = 1;
    u8 count = 1;
    std::string map{kNoText};
    std::array<s32, 3> point{};
    s32 yaw = 0;
    PlacementOrigin origin{};

    bool operator==(const PlacementLine& other) const = default;
};

} // namespace gdl::game
