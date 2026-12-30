#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredPackageRuleChain.h"

namespace gdl {

struct PackageMount {
    StoreEntry entry;
    std::shared_ptr<const MountedAddon> mounted = nullptr;
    std::optional<AddonCode> keptOutBy = std::nullopt;
};

class PackageMountBuilder {
public:
    using RetirementObserver = std::function<void(const PackageId&, AddonCode)>;

    PackageMountBuilder(StoredPackageRuleChain proof, RefusalRetryStrategy partRetries,
                        RetirementObserver observer);

    PackageMount build(const StoreEntry& entry, const std::stop_token& stop = {}) const;

private:
    PackageMount buildFromProof(const StoreEntry& entry, const std::stop_token& stop) const;

    StoredPackageRuleChain m_proof;
    RefusalRetryStrategy m_partRetries;
    RetirementObserver m_observer;
};

} // namespace gdl
