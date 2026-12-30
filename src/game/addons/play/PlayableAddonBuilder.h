#pragma once

#include <optional>
#include <string_view>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/core/Types.h"

#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/ArrivalLimits.h"

namespace gdl::game {

struct PlayableReading {
    JudgedPackage judged;
    std::optional<PlayableAddon> addon = std::nullopt;
};

class PlayableAddonBuilder {
public:
    static constexpr u64 kMostFileBytes = 16'777'216;

    static bool needsReading(const AcceptedPackage& package) noexcept;
    static std::optional<PlayableAddon> buildUnread(const MountedAddon& mounted);
    static PlayableReading build(PackageSource& source, const PackageId& expectedId,
                                 std::string_view gameVersion, AddonOrigin origin,
                                 u64 mostEntryBytes = ArrivalLimits::kMostTypedEntryBytes);
};

} // namespace gdl::game
