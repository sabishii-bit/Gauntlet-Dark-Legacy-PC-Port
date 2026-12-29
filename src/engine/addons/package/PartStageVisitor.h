#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/ManifestBuilder.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/core/Types.h"

namespace gdl {

class PartStageVisitor {
public:
    PartStageVisitor(const ManifestRuleSet& rules, RefusalObserver& unknownNames,
                     std::optional<u64>& askedBytes) noexcept;

    std::optional<PackageRefusal> visit(PackageWindowIterator& windows,
                                        AcceptedPackage& package) const;

private:
    std::optional<PackageRefusal> readDefinition(const std::vector<u8>& body,
                                                 const DefinitionSite& site,
                                                 const DefinitionRuleSet& rules,
                                                 std::span<const std::string> palette,
                                                 AcceptedPackage& package) const;

    ManifestRuleSet m_rules;
    RefusalObserver& m_unknownNames;
    std::optional<u64>& m_askedBytes;
};

} // namespace gdl
