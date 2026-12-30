#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/AddonVerbFlyweight.h"

namespace gdl::game {

enum class AddonCheckDepth : u8 { Manifest, Full };

struct AddonSettingAssignment {
    std::string name;
    std::string value;

    bool operator==(const AddonSettingAssignment&) const = default;
};

struct AddonUsageFault {
    std::optional<std::string> argument;

    bool operator==(const AddonUsageFault&) const = default;
};

struct AddonVerbRequest {
    AddonVerb verb = AddonVerb::Check;
    std::optional<std::string> report;
    std::optional<std::string> store;
    std::optional<AddonUsageFault> fault;
    std::vector<std::string> arguments;
    bool movesToEnd = false;
    AddonCheckDepth depth = AddonCheckDepth::Full;
    bool depthGiven = false;
    std::vector<AddonSettingAssignment> settings;
    std::vector<std::string> gameWords;
};

} // namespace gdl::game
