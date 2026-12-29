#pragma once

#include <optional>
#include <span>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/ManifestBuilder.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/core/Types.h"

namespace gdl {

struct SourceVerdict {
    bool sound = false;
    bool complete = false;
    std::optional<PackageRefusal> failure = std::nullopt;
};

class SourceTextFacade {
public:
    static SourceVerdict readManifest(std::span<const u8> bytes, const ManifestRuleSet& rules,
                                      RefusalObserver& observer, SourceManifest& manifest) noexcept;
    static SourceVerdict readDefinition(std::span<const u8> bytes, const DefinitionRuleSet& rules,
                                        DefinitionBuilder& builder,
                                        RefusalObserver& observer) noexcept;
    static std::optional<SourcePosition> positionOf(std::span<const u8> bytes, u64 place) noexcept;
};

} // namespace gdl
