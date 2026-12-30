#include "engine/addons/store/FolderRuleChain.h"

#include <algorithm>
#include <array>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

namespace {

using PackageNames = std::set<std::string, std::less<>>;

constexpr std::array kProblemsOfAPlace{AddonCode::PackageMissing, AddonCode::PackageNotLocal,
                                       AddonCode::PackageNotRegular};

std::string_view problemOf(AddonCode code) {
    return AddonCodeFlyweight::row(code).spelling;
}

std::string fileNameOf(const StoreEntry& entry) {
    return StoredNameAdapter::textOf(StoredNameAdapter::packageName(entry.addon, entry.id));
}

bool cannotBeJudged(const PackageFolderListing& folder) {
    return !folder.isComplete() && !folder.isLost();
}

void noteWhatStands(StoreEntry& entry, const FileLook& look) {
    switch (look.presence) {
    case FilePresence::File:
        if (std::ranges::contains(kProblemsOfAPlace, entry.problem, problemOf)) {
            entry.problem.clear();
        }
        break;
    case FilePresence::Unreadable: break;
    case FilePresence::NotLocal: entry.problem = problemOf(AddonCode::PackageNotLocal); break;
    default: entry.problem = problemOf(AddonCode::PackageNotRegular); break;
    }
}

bool staysInTheList(StoreEntry& entry, const StoreFolderListing& folders,
                    FolderReconciliation& reconciled) {
    if (entry.removing) {
        return true;
    }
    const bool isInstalled = entry.state == StoredState::Installed;
    const PackageFolderListing& own = isInstalled ? folders.packages : folders.received;
    const PackageFolderListing& other = isInstalled ? folders.received : folders.packages;
    const std::string name = fileNameOf(entry);
    const StoredFile* const inOwn = own.packageNamed(name);
    const StoredFile* const inOther = other.packageNamed(name);
    if (inOwn != nullptr) {
        noteWhatStands(entry, inOwn->look);
        if (inOther != nullptr && StoreFolderIterator::isFileOrLink(inOther->look)) {
            ++reconciled.untaken;
        }
        if (isInstalled && inOther != nullptr && inOther->look.presence == FilePresence::File) {
            reconciled.copiesInReceived.push_back(inOther->name);
        }
        return true;
    }
    if (cannotBeJudged(own)) {
        return true;
    }
    if (inOther != nullptr) {
        entry.state = StoredState::Received;
        entry.enabled = false;
        noteWhatStands(entry, inOther->look);
        if (!isInstalled && inOther->look.presence == FilePresence::File) {
            reconciled.toMoveToReceived.push_back(inOther->name);
        }
        return true;
    }
    if (!own.isLost() && cannotBeJudged(other)) {
        return true;
    }
    if (own.isLost() || std::ranges::contains(own.inAnotherCase, name) ||
        entry.problem == problemOf(AddonCode::PackageMissing)) {
        entry.problem = problemOf(AddonCode::PackageMissing);
        return true;
    }
    reconciled.dropped.push_back({.id = entry.id, .addon = entry.addon});
    return false;
}

PackageNames namesOf(const StoreFolderListing& folders) {
    PackageNames names;
    for (const PackageFolderListing& folder :
         {std::cref(folders.packages), std::cref(folders.received)}) {
        for (const StoredFile& file : folder.packages) {
            names.insert(file.fileName);
        }
    }
    return names;
}

std::vector<UnlistedPackage> unlistedIn(const StoreFolderListing& folders,
                                        const PackageNames& listed) {
    std::vector<UnlistedPackage> unlisted;
    for (const std::string& name : namesOf(folders)) {
        if (listed.contains(name)) {
            continue;
        }
        for (const PackageFolder folder : {PackageFolder::Received, PackageFolder::Packages}) {
            const PackageFolderListing& listing =
                folder == PackageFolder::Received ? folders.received : folders.packages;
            if (const StoredFile* const file = listing.packageNamed(name)) {
                unlisted.push_back(
                    {.place = {.folder = folder, .name = file->name}, .look = file->look});
            }
        }
    }
    return unlisted;
}

usize countOfFiles(const std::vector<UnlistedPackage>& unlisted) {
    return static_cast<usize>(std::ranges::count_if(unlisted, [](const UnlistedPackage& package) {
        return StoreFolderIterator::isFileOrLink(package.look);
    }));
}

} // namespace

FolderReconciliation FolderRuleChain::reconcile(const StoreFolderListing& folders,
                                                StoreIndexMemento index) {
    FolderReconciliation reconciled;
    PackageNames listed;
    std::vector<StoreEntry> staying;
    for (StoreEntry& entry : index.entries) {
        listed.insert(fileNameOf(entry));
        if (staysInTheList(entry, folders, reconciled)) {
            staying.push_back(std::move(entry));
        }
    }
    index.entries = std::move(staying);
    reconciled.index = std::move(index);
    reconciled.unlisted = unlistedIn(folders, listed);
    reconciled.untaken = std::min(reconciled.untaken + countOfFiles(reconciled.unlisted) +
                                      folders.packages.strangers + folders.received.strangers,
                                  StoreLimits::kMostCountedStrangers);
    if (cannotBeJudged(folders.packages) || cannotBeJudged(folders.received)) {
        reconciled.code = AddonCode::StoreIncomplete;
    }
    return reconciled;
}

} // namespace gdl
