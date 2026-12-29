#include "engine/addons/package/PackageRuleChain.h"

#include "engine/core/Types.h"

namespace gdl {

PackageRuleChain::PackageRuleChain(const KindCheckStrategy& checks) noexcept : m_checks(checks) {}

std::optional<PackageRefusal> PackageRuleChain::judge(const PackageManifest& manifest,
                                                      const RefusalObserver& unknownNames) const {
    if (!unknownNames.refusals().empty()) {
        return unknownNames.refusals().at(0);
    }
    for (usize index = 0; index < manifest.providedCount; ++index) {
        std::optional<PackageRefusal> refusal =
            m_checks.checkPackage(manifest.provided.at(index), manifest);
        if (refusal.has_value()) {
            (*refusal).stage = IntakeStage::S6;
            return refusal;
        }
    }
    return std::nullopt;
}

} // namespace gdl
