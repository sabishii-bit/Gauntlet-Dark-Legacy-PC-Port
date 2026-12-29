#pragma once

#include <optional>
#include <span>

#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/core/Types.h"

namespace gdl::game {

class RoomPresetCheckStrategy final : public KindCheckStrategy {
public:
    static constexpr u8 kKindNumber = 8;

    static std::span<const KindField> fields() noexcept;

    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& manifest,
                                             const PackagePartTable& parts) const override;
};

} // namespace gdl::game
