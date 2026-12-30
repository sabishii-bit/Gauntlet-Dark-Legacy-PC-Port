#pragma once

#include <array>
#include <memory>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"

#include "game/addons/play/AddonPlaySet.h"

namespace gdl::game {

struct SetFinding {
    PackageId id;
    AddonCode code = AddonCode::End;
    std::array<RefusalValue, kMostAddonCodeValues> values{};
    bool leavesTheSet = false;
    bool exceedsByItself = false;

    bool operator==(const SetFinding& other) const = default;
};

struct PlaySetVerdict {
    std::shared_ptr<const AddonPlaySet> set;
    std::vector<SetFinding> findings;
};

} // namespace gdl::game
