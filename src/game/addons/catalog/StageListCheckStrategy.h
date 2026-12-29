#pragma once

#include <vector>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"

namespace gdl::game {

class StageListCheckStrategy final : public NoKindChecks {
public:
    static constexpr u8 kKindNumber = 4;

    void beginPackage() override;
    DefinitionBuilder& openDefinition(const DefinitionSite& site,
                                      const PackageManifest& manifest) override;

    const StageList* listOf(usize providedEntry) const noexcept;

private:
    std::vector<StageListBuilder> m_builders;
};

} // namespace gdl::game
