#include "engine/addons/store/StoredPackageRuleChain.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <new>
#include <optional>
#include <stop_token>
#include <utility>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageSourceAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

namespace {

struct StatePlace {
    StoreFolder folder = StoreFolder::Received;
    PackageFolder packages = PackageFolder::Received;
};

constexpr std::array kPlacesByState{
    StatePlace{.folder = StoreFolder::Packages, .packages = PackageFolder::Packages},
    StatePlace{.folder = StoreFolder::Received, .packages = PackageFolder::Received}};

PackageRefusal unreadable(const FileLook& look) {
    PackageRefusal refusal{.code = AddonCode::PackageUnreadable};
    if (look.refusal.has_value()) {
        refusal.values.front() = RefusalValue::ofInteger(look.refusal->number);
    }
    return refusal;
}

PackageRefusal faultOfTheReader(AddonCode code) {
    return {.code = code, .values = {RefusalValue::ofWord(AddonWord::S0)}};
}

std::optional<PackageRefusal> judgeFile(const FileLook& look) {
    switch (look.presence) {
    case FilePresence::File: return std::nullopt;
    case FilePresence::Folder:
    case FilePresence::Link:
    case FilePresence::Other: return PackageRefusal{.code = AddonCode::PackageNotRegular};
    case FilePresence::NotLocal: return PackageRefusal{.code = AddonCode::PackageNotLocal};
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return PackageRefusal{.code = AddonCode::PackageMissing};
    case FilePresence::Unreadable: break;
    }
    return unreadable(look);
}

std::optional<PackageRefusal> judgeFolder(const FileLook& look) {
    switch (look.presence) {
    case FilePresence::Folder: return std::nullopt;
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return PackageRefusal{.code = AddonCode::PackageMissing};
    default: return unreadable(look);
    }
}

std::optional<PackageRefusal> judgePlace(const StoreFolderFacade& folder, StoreFolder place,
                                         const StoredPackageName& name,
                                         RefusalRetryStrategy retries) {
    const FolderLook listing = retries.run([&] { return folder.list(place); });
    if (std::optional<PackageRefusal> refusal = judgeFolder(listing.folder)) {
        return refusal;
    }
    const std::filesystem::path wanted(StoredNameAdapter::textOf(name));
    const auto listed = std::ranges::find(listing.names, wanted, &ListedName::name);
    if (listed == listing.names.end()) {
        return PackageRefusal{.code = AddonCode::PackageMissing};
    }
    return judgeFile(listed->look);
}

bool isOfItsAddon(const PackageManifest& manifest, const StoreEntry& entry) {
    return manifest.bytes.characters(manifest.id) == entry.addon.text();
}

StoredPackageProof refused(PackageRefusal refusal) {
    return {.refusal = std::move(refusal)};
}

} // namespace

StoredPackageOpening StoredPackageRuleChain::openInPlace(const StoreFolderFacade& folder,
                                                         const StoreEntry& entry,
                                                         RefusalRetryStrategy retries) {
    const StatePlace& state = kPlacesByState.at(std::to_underlying(entry.state));
    const PackagePlace place{.folder = state.packages,
                             .name = StoredNameAdapter::packageName(entry.addon, entry.id)};
    if (std::optional<PackageRefusal> refusal =
            judgePlace(folder, state.folder, place.name, retries)) {
        return {.refusal = std::move(refusal)};
    }
    StoreFileOpening opening = retries.run([&] { return folder.open(place); });
    if (std::optional<PackageRefusal> refusal = judgeFile(opening.found)) {
        return {.refusal = std::move(refusal)};
    }
    if (opening.file->length() != entry.fileBytes) {
        return {.refusal = PackageRefusal{.code = AddonCode::PackageCorrupt}};
    }
    return {.file = std::move(opening.file)};
}

PackageRefusal StoredPackageRuleChain::inWordsOfTheStore(PackageRefusal refusal) {
    switch (refusal.code) {
    case AddonCode::FileIdentity: return {.code = AddonCode::PackageCorrupt};
    case AddonCode::FileChanged: return {.code = AddonCode::PackageChanged};
    case AddonCode::FileUnreadable:
        return {.code = AddonCode::PackageUnreadable, .values = std::move(refusal.values)};
    default: return refusal;
    }
}

StoredPackageRuleChain::StoredPackageRuleChain(StoreFolderFacade folder, PackageJudge judge,
                                               RefusalRetryStrategy retries)
    : m_folder(std::move(folder)), m_judge(std::move(judge)), m_retries(retries) {}

StoredPackageProof StoredPackageRuleChain::prove(const StoreEntry& entry, IntakeDepth depth,
                                                 const std::stop_token& stop) const {
    StoredPackageProof proof;
    try {
        proof = judgeInOrder(entry, depth, stop);
    } catch (const std::bad_alloc&) {
        proof = refused(faultOfTheReader(AddonCode::IntakeMemory));
    } catch (...) {
        proof = refused(faultOfTheReader(AddonCode::IntakeInternal));
    }
    return stop.stop_requested() ? StoredPackageProof{} : std::move(proof);
}

StoredPackageProof StoredPackageRuleChain::judgeInOrder(const StoreEntry& entry, IntakeDepth depth,
                                                        const std::stop_token& stop) const {
    StoredPackageOpening opening = openInPlace(m_folder, entry, m_retries);
    if (opening.refusal.has_value()) {
        return refused(*std::move(opening.refusal));
    }
    StoredPackageSourceAdapter source(*opening.file, m_retries, stop);
    JudgedPackage judged = m_judge(source, depth, entry.id);
    if (judged.result.refusal.has_value()) {
        return refused(inWordsOfTheStore(*std::move(judged.result.refusal)));
    }
    if (!judged.result.accepted.has_value() || !judged.labels.has_value()) {
        return refused(faultOfTheReader(AddonCode::IntakeInternal));
    }
    if (!isOfItsAddon(judged.result.accepted->manifest, entry)) {
        return refused({.code = AddonCode::PackageCorrupt});
    }
    return {.proven = ProvenPackage{.file = std::move(opening.file),
                                    .package = std::make_unique<const AcceptedPackage>(
                                        *std::move(judged.result.accepted)),
                                    .labels = *std::move(judged.labels)}};
}

} // namespace gdl
