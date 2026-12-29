#pragma once

#include <optional>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/core/Types.h"

namespace gdl {

struct KindEntryFault {
    AddonWord reason = AddonWord::End;
    std::optional<usize> field = std::nullopt;

    bool operator==(const KindEntryFault& other) const = default;
};

class KindCheckStrategy {
public:
    virtual ~KindCheckStrategy() = default;

    virtual std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                                     const PackageManifest& manifest,
                                                     const PackagePartTable& parts) const = 0;
};

class NoKindChecks final : public KindCheckStrategy {
public:
    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& manifest,
                                             const PackagePartTable& parts) const override;
};

} // namespace gdl
