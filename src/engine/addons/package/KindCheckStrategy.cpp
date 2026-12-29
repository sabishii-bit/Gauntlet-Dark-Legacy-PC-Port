#include "engine/addons/package/KindCheckStrategy.h"

namespace gdl {

std::optional<KindEntryFault> NoKindChecks::checkEntry(const ProvidedEntry& /*entry*/,
                                                       const PackageManifest& /*manifest*/,
                                                       const PackagePartTable& /*parts*/) const {
    return std::nullopt;
}

} // namespace gdl
