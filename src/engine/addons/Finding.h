#pragma once

#include <array>
#include <string>
#include <string_view>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

inline constexpr std::string_view kNoFindingFile = "-";

struct FindingPlace {
    u64 line = 0;
    u64 column = 0;

    bool operator==(const FindingPlace& other) const = default;
};

struct Finding {
    std::string path{kNoFindingFile};
    std::string part{kNoText};
    FindingPlace place{};
    AddonCode code = AddonCode::End;
    std::array<RefusalValue, kMostAddonCodeValues> values{};

    bool operator==(const Finding& other) const = default;
};

} // namespace gdl
