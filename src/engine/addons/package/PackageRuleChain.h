#pragma once

#include <optional>

#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalObserver.h"

namespace gdl {

class PackageRuleChain {
public:
    explicit PackageRuleChain(const KindCheckStrategy& checks) noexcept;
    explicit PackageRuleChain(KindCheckStrategy&&) = delete;

    std::optional<PackageRefusal> judge(const PackageManifest& manifest,
                                        const RefusalObserver& unknownNames) const;

private:
    const KindCheckStrategy& m_checks;
};

} // namespace gdl
