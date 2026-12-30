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

PackageRefusal inWordsOfTheStore(PackageRefusal refusal) {
    switch (refusal.code) {
    case AddonCode::FileIdentity: return {.code = AddonCode::PackageCorrupt};
    case AddonCode::FileChanged: return {.code = AddonCode::PackageChanged};
    case AddonCode::FileUnreadable:
        return {.code = AddonCode::PackageUnreadable, .values = std::move(refusal.values)};
    default: return refusal;
    }
}

bool isOfItsAddon(const PackageManifest& manifest, const StoreEntry& entry) {
    return manifest.bytes.characters(manifest.id) == entry.addon.text();
}

StoredPackageProof refused(PackageRefusal refusal) {
    return {.refusal = std::move(refusal)};
}

} // namespace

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
    const StatePlace& state = kPlacesByState.at(std::to_underlying(entry.state));
    const PackagePlace place{.folder = state.packages,
                             .name = StoredNameAdapter::packageName(entry.addon, entry.id)};
    if (std::optional<PackageRefusal> refusal = judgePlace(state.folder, place)) {
        return refused(*std::move(refusal));
    }
    StoreFileOpening opening = m_retries.run([&] { return m_folder.open(place); });
    if (std::optional<PackageRefusal> refusal = judgeFile(opening.found)) {
        return refused(*std::move(refusal));
    }
    if (opening.file->length() != entry.fileBytes) {
        return refused({.code = AddonCode::PackageCorrupt});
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

std::optional<PackageRefusal> StoredPackageRuleChain::judgePlace(StoreFolder folder,
                                                                 const PackagePlace& place) const {
    const FolderLook listing = m_retries.run([&] { return m_folder.list(folder); });
    if (std::optional<PackageRefusal> refusal = judgeFolder(listing.folder)) {
        return refusal;
    }
    const std::filesystem::path name(StoredNameAdapter::textOf(place.name));
    const auto listed = std::ranges::find(listing.names, name, &ListedName::name);
    if (listed == listing.names.end()) {
        return PackageRefusal{.code = AddonCode::PackageMissing};
    }
    return judgeFile(listed->look);
}

} // namespace gdl
