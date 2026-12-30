#include "engine/addons/store/StoreEntryWordAdapter.h"

#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

template <class Fits> EntryPlace onlyLiveEntry(std::span<const StoreEntry> entries, Fits fits) {
    usize found = 0;
    usize placeOfTheLast = 0;
    for (usize place = 0; const StoreEntry& entry : entries) {
        if (!entry.removing && fits(entry)) {
            ++found;
            placeOfTheLast = place;
        }
        ++place;
    }
    if (found == 1) {
        return placeOfTheLast;
    }
    return Unexpected(EntryWordRefusal{.code = found == 0 ? AddonCode::StoreUnknownPackage
                                                          : AddonCode::StoreAmbiguousId,
                                       .found = found});
}

} // namespace

EntryPlace StoreEntryWordAdapter::fromPackageId(std::span<const StoreEntry> entries,
                                                std::string_view word) {
    const std::optional<PackageId> id = PackageIdTextAdapter::fromText(word);
    return onlyLiveEntry(entries, [&id](const StoreEntry& entry) { return entry.id == id; });
}

EntryPlace StoreEntryWordAdapter::fromPackageOrAddonId(std::span<const StoreEntry> entries,
                                                       std::string_view word) {
    const std::optional<PackageId> id = PackageIdTextAdapter::fromText(word);
    return onlyLiveEntry(entries, [&id, word](const StoreEntry& entry) {
        return entry.id == id || entry.addon.text() == word;
    });
}

} // namespace gdl
