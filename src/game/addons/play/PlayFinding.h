#pragma once

#include <string>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"

namespace gdl::game {

struct PlayFinding {
    PackageId addon;
    AddonCode code = AddonCode::End;
    std::string subject;
    std::string level;

    bool operator==(const PlayFinding& other) const = default;
};

} // namespace gdl::game
