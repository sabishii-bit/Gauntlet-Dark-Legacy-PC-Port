#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

struct StoredFile {
    std::string fileName;
    StoredPackageName name;
    FileLook look;

    bool operator==(const StoredFile&) const = default;
};

struct PackageFolderListing {
    FileLook folder;
    std::vector<StoredFile> packages;
    std::vector<std::string> inAnotherCase;
    usize strangers = 0;

    bool isComplete() const noexcept;
    bool isLost() const noexcept;
    const StoredFile* packageNamed(std::string_view fileName) const;
};

struct StoreFolderListing {
    PackageFolderListing packages;
    PackageFolderListing received;
};

class StoreFolderIterator {
public:
    static StoreFolderListing list(const StoreFolderFacade& store);

    static bool isFileOrLink(const FileLook& look) noexcept;
};

} // namespace gdl
