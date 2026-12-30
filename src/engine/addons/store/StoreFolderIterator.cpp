#include "engine/addons/store/StoreFolderIterator.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Strings.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

namespace {

void visitName(PackageFolderListing& listing, const ListedName& listed) {
    if (listed.look.presence == FilePresence::Absent) {
        return;
    }
    std::string text = FileNameTextAdapter::utf8Of(listed.name);
    if (const std::optional<StoredPackageName> name = StoredNameAdapter::packageNameFrom(text)) {
        listing.packages.push_back(
            {.fileName = std::move(text), .name = *name, .look = listed.look});
        return;
    }
    if (StoreFolderIterator::isFileOrLink(listed.look)) {
        ++listing.strangers;
    }
    std::string lowered = toLowerAscii(text);
    if (StoredNameAdapter::packageNameFrom(lowered)) {
        listing.inAnotherCase.push_back(std::move(lowered));
    }
}

PackageFolderListing listingOf(const FolderLook& found) {
    PackageFolderListing listing;
    const auto vanished =
        std::ranges::find(found.names, FilePresence::FolderAbsent,
                          [](const ListedName& listed) { return listed.look.presence; });
    if (vanished != found.names.end()) {
        listing.folder = vanished->look;
        return listing;
    }
    listing.folder = found.folder;
    for (const ListedName& listed : found.names) {
        visitName(listing, listed);
    }
    std::ranges::sort(listing.packages, {}, &StoredFile::fileName);
    return listing;
}

} // namespace

bool PackageFolderListing::isComplete() const noexcept {
    return folder.presence == FilePresence::Folder;
}

bool PackageFolderListing::isLost() const noexcept {
    return folder.presence == FilePresence::Absent || folder.presence == FilePresence::FolderAbsent;
}

const StoredFile* PackageFolderListing::packageNamed(std::string_view fileName) const {
    const auto listed = std::ranges::lower_bound(packages, fileName, {}, &StoredFile::fileName);
    return listed == packages.end() || listed->fileName != fileName ? nullptr : &*listed;
}

StoreFolderListing StoreFolderIterator::list(const StoreFolderFacade& store) {
    StoreFolderListing listing;
    listing.packages = listingOf(store.list(StoreFolder::Packages));
    listing.received = listingOf(store.list(StoreFolder::Received));
    return listing;
}

bool StoreFolderIterator::isFileOrLink(const FileLook& look) noexcept {
    return look.presence == FilePresence::File || look.presence == FilePresence::NotLocal ||
           look.presence == FilePresence::Link;
}

} // namespace gdl
