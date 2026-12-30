#pragma once

#include <optional>
#include <string>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/StoreIndexMemento.h"

namespace gdl {

struct EnableConflict {
    AddonCode code = AddonCode::DefinitionClash;
    std::string kind;
    std::string thing;
    PackageId first;
    PackageId second;

    bool operator==(const EnableConflict&) const = default;
};

class EnableConflictStrategy {
public:
    virtual ~EnableConflictStrategy() = default;

    virtual std::optional<EnableConflict> conflictOf(const StoreEntry& earlier,
                                                     const StoreEntry& later) const = 0;
};

} // namespace gdl
