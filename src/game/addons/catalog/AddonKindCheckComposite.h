#pragma once

#include <optional>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/RoomPresetCheckStrategy.h"
#include "game/addons/catalog/StageListCheckStrategy.h"

namespace gdl::game {

class AddonKindCheckComposite final : public KindCheckStrategy {
public:
    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& manifest,
                                             const PackagePartTable& parts) const override;
    void beginPackage() override;
    DefinitionBuilder& openDefinition(const DefinitionSite& site,
                                      const PackageManifest& manifest) override;
    std::optional<PackageRefusal> checkPackage(const ProvidedEntry& entry,
                                               const PackageManifest& manifest) const override;

    const StageListCheckStrategy& stageLists() const noexcept;

private:
    const KindCheckStrategy& checksOf(u8 kindNumber) const noexcept;

    RoomPresetCheckStrategy m_roomPresets;
    StageListCheckStrategy m_stageLists;
};

} // namespace gdl::game
