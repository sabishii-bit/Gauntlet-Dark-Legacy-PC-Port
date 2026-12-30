#pragma once

#include <filesystem>
#include <optional>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Types.h"

namespace gdl {

class ArrivalCapacityRuleChain {
public:
    static std::optional<PackageRefusal>
    spaceFault(StoreFileSystem& fileSystem, const std::filesystem::path& root, u64 fileBytes);
    static std::optional<PackageRefusal> entryFault(const StoreIndexMemento& index,
                                                    const PackageId& arriving);
};

} // namespace gdl
