#pragma once

#include <optional>
#include <span>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

namespace gdl {

struct EntryProblem {
    PackageId id;
    AddonCode code = AddonCode::PackageMissing;
};

struct PlannedMount {
    usize place = 0;
    std::optional<AddonCode> problem = std::nullopt;

    bool operator==(const PlannedMount&) const = default;
};

struct MountPlan {
    std::vector<PlannedMount> mounts;
    std::optional<usize> passedOver = std::nullopt;
};

struct HostSet {
    std::vector<PlannedMount> mounts;
    u64 fileBytes = 0;
};

class MountPlanBuilder {
public:
    static MountPlan build(std::span<const StoreEntry> entries,
                           std::span<const EntryProblem> foundByThisOpen,
                           const std::optional<StoredAddonId>& playedFromAFolder = std::nullopt);

    static HostSet hostSet(const MountPlan& plan, std::span<const StoreEntry> entries);
};

} // namespace gdl
