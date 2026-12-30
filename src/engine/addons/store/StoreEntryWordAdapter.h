#pragma once

#include <span>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

struct EntryWordRefusal {
    AddonCode code = AddonCode::StoreUnknownPackage;
    usize found = 0;

    bool operator==(const EntryWordRefusal&) const = default;
};

using EntryPlace = Expected<usize, EntryWordRefusal>;

class StoreEntryWordAdapter {
public:
    static EntryPlace fromPackageId(std::span<const StoreEntry> entries, std::string_view word);
    static EntryPlace fromPackageOrAddonId(std::span<const StoreEntry> entries,
                                           std::string_view word);
};

} // namespace gdl
