#include "engine/addons/store/PackageInstallCommand.h"

#include <algorithm>
#include <filesystem>
#include <new>
#include <optional>
#include <utility>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/ArrivalCapacityRuleChain.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/SettingInheritanceBuilder.h"
#include "engine/addons/store/StagedArrivalAdapter.h"
#include "engine/addons/store/StoreEntryBuilder.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageSourceAdapter.h"
#include "engine/core/Expected.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

PackageRefusal withNumber(AddonCode code, const std::optional<SystemRefusal>& refusal) {
    PackageRefusal reason{.code = code};
    if (refusal.has_value()) {
        reason.values.front() = RefusalValue::ofInteger(refusal->number);
    }
    return reason;
}

PackageRefusal ofTheText(u64 textBytes, const StoreIndexMemento& index) {
    const auto removing = std::ranges::count(index.entries, true, &StoreEntry::removing);
    return {.code = AddonCode::StoreFull,
            .values = {RefusalValue::ofInteger(textBytes),
                       RefusalValue::ofInteger(StoreLimits::kMostIndexBytes),
                       RefusalValue::ofInteger(static_cast<u64>(removing))}};
}

PackageInstallRefusal ofTheStore(PackageRefusal reason) {
    return {.reason = std::move(reason)};
}

PackageInstallRefusal ofTheSource(PackageRefusal reason) {
    return {.reason = std::move(reason), .isAboutTheSource = true};
}

PackageInstallRefusal ofTheReader(AddonCode code) {
    return ofTheSource({.code = code, .values = {RefusalValue::ofWord(AddonWord::S0)}});
}

PackageInstallRefusal ofTheStaging(PackageRefusal reason) {
    return reason.code == AddonCode::StoreUnwritable ? ofTheStore(std::move(reason))
                                                     : ofTheSource(std::move(reason));
}

PackageInstallRefusal ofTheCopy(PackageRefusal reason) {
    if (reason.code == AddonCode::FileUnreadable) {
        return ofTheStore({.code = AddonCode::StoreUnwritable, .values = std::move(reason.values)});
    }
    return ofTheSource(std::move(reason));
}

PackageInstallRefusal ofThePublish(const PublishRefusal& refusal, const StoreIndexMemento& index) {
    return ofTheStore(refusal.textBytes ? ofTheText(*refusal.textBytes, index)
                                        : withNumber(refusal.code, refusal.refusal));
}

PackageInstallRefusal ofTheOpening(const StoreOpening& opening) {
    PackageInstallRefusal refusal =
        ofTheStore(withNumber(opening.code.value_or(AddonCode::StoreUnwritable), opening.refusal));
    if (opening.indexBytes) {
        refusal.reason = ofTheText(*opening.indexBytes, {});
    }
    refusal.neededGame = opening.neededGame;
    return refusal;
}

StoredPackageName nameOf(const StoreEntry& entry) {
    return StoredNameAdapter::packageName(entry.addon, entry.id);
}

std::optional<PackageRefusal> placeFault(const FileLook& found) {
    switch (found.presence) {
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return std::nullopt;
    case FilePresence::Unreadable: return withNumber(AddonCode::StoreUnwritable, found.refusal);
    default: return PackageRefusal{.code = AddonCode::StoreNameTaken};
    }
}

std::optional<PackageRefusal> nameFault(const OpenStore& store, const StoreEntry& arriving) {
    const StoredPackageName name = nameOf(arriving);
    const bool hasAnotherEntry =
        std::ranges::any_of(store.index().entries, [&](const StoreEntry& entry) {
            return entry.id != arriving.id && nameOf(entry) == name;
        });
    if (hasAnotherEntry) {
        return PackageRefusal{.code = AddonCode::StoreNameTaken};
    }
    for (const PackageFolder folder : {PackageFolder::Packages, PackageFolder::Received}) {
        if (std::optional<PackageRefusal> fault =
                placeFault(store.folder().look(PackagePlace{.folder = folder, .name = name}))) {
            return fault;
        }
    }
    return std::nullopt;
}

bool holds(const StoreIndexMemento& index, const PackageId& package) {
    return std::ranges::any_of(index.entries, [&](const StoreEntry& entry) {
        return entry.id == package && !entry.removing;
    });
}

StoreIndexMemento withLast(StoreIndexMemento index, const StoreEntry& entry) {
    std::erase_if(index.entries, [&](const StoreEntry& former) { return former.id == entry.id; });
    index.entries.push_back(entry);
    return index;
}

} // namespace

PackageInstallCommand::PackageInstallCommand(StoreMeans means, std::filesystem::path installation)
    : m_means(std::move(means)), m_installation(std::move(installation)) {}

Expected<InstalledPackage, PackageInstallRefusal>
PackageInstallCommand::execute(const PackageInstallRequest& request) const {
    const Expected<StoreRoot, StoreRootRefusal> root =
        StoreRootRuleChain(m_means.fileSystem, m_installation).judge(request.store);
    if (!root) {
        return Unexpected(ofTheStore(withNumber(root.error().code, root.error().refusal)));
    }
    const Expected<ArrivalSource, PackageRefusal> source =
        StagedArrivalAdapter(m_means.fileSystem, root->folder, m_means.retries())
            .openSource(request.source);
    if (!source) {
        return Unexpected(ofTheSource(source.error()));
    }
    if (std::optional<PackageRefusal> fault = ArrivalCapacityRuleChain::spaceFault(
            m_means.fileSystem, root->folder, source->file->length())) {
        return Unexpected(ofTheStore(*std::move(fault)));
    }
    if (!root->exists) {
        if (Fault fault = makeRoot(root->folder)) {
            return Unexpected(*std::move(fault));
        }
    }
    const StoreOpening opening =
        StoreOpenFacade(m_means, m_installation).open({.named = request.store});
    Expected<InstalledPackage, PackageInstallRefusal> installed =
        opening.store == nullptr ? Unexpected(ofTheOpening(opening))
                                 : installInto(*opening.store, *source);
    if (installed) {
        installed->note = opening.note;
    } else {
        installed.error().note = opening.note;
    }
    return installed;
}

PackageInstallCommand::Fault
PackageInstallCommand::makeRoot(const std::filesystem::path& root) const {
    const StoreFolderFacade folder(m_means.fileSystem, root);
    const FileChange made = folder.makeRoot();
    if (made.outcome == FileChangeOutcome::NameTaken) {
        return std::nullopt;
    }
    if (!made.isDone()) {
        return ofTheStore(withNumber(AddonCode::StoreUnwritable, made.refusal));
    }
    if (const FileChange flushed = folder.flushFolderAroundRoot(); !flushed.isDone()) {
        log::warn("The folder around the new add-ons' folder could not be flushed to the device "
                  "({}).",
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
    return std::nullopt;
}

Expected<InstalledPackage, PackageInstallRefusal>
PackageInstallCommand::installInto(OpenStore& store, const ArrivalSource& source) const {
    if (const std::optional<PublishRefusal> refusal = store.makeFolders()) {
        return Unexpected(ofThePublish(*refusal, store.index()));
    }
    StagedArrivalAdapter arrival(m_means.fileSystem, store.folder().root(), m_means.retries());
    const Expected<StoreEntry, PackageInstallRefusal> entry = bringIn(store, arrival, source);
    if (!entry) {
        return Unexpected(entry.error());
    }
    if (holds(store.index(), entry->id)) {
        return InstalledPackage{.id = entry->id};
    }
    std::optional<PackageRefusal> unfit =
        ArrivalCapacityRuleChain::entryFault(store.index(), entry->id);
    if (!unfit) {
        unfit = nameFault(store, *entry);
    }
    if (unfit) {
        return Unexpected(ofTheStore(*std::move(unfit)));
    }
    if (Fault fault = publishAndPlace(store, *arrival.staged(), *entry)) {
        return Unexpected(*std::move(fault));
    }
    arrival.release();
    return InstalledPackage{.id = entry->id, .changed = true};
}

Expected<StoreEntry, PackageInstallRefusal>
PackageInstallCommand::bringIn(const OpenStore& store, StagedArrivalAdapter& arrival,
                               const ArrivalSource& source) const {
    try {
        if (std::optional<PackageRefusal> refusal = arrival.stage(source)) {
            return Unexpected(ofTheStaging(*std::move(refusal)));
        }
        return judgeCopy(store, *arrival.staged());
    } catch (const std::bad_alloc&) {
        return Unexpected(ofTheReader(AddonCode::IntakeMemory));
    } catch (...) {
        return Unexpected(ofTheReader(AddonCode::IntakeInternal));
    }
}

Expected<StoreEntry, PackageInstallRefusal>
PackageInstallCommand::judgeCopy(const OpenStore& store, const StagedArrival& copy) const {
    const StoreFileOpening opening =
        m_means.retries().run([&] { return store.folder().open(copy.name); });
    if (opening.file == nullptr) {
        return Unexpected(
            ofTheStore(withNumber(AddonCode::StoreUnwritable, opening.found.refusal)));
    }
    StoredPackageSourceAdapter source(*opening.file, m_means.retries());
    JudgedPackage judged = m_means.judge(source, IntakeDepth::Full, copy.id);
    if (judged.result.refusal) {
        return Unexpected(ofTheCopy(*std::move(judged.result.refusal)));
    }
    if (!judged.result.accepted || !judged.labels) {
        return Unexpected(ofTheReader(AddonCode::IntakeInternal));
    }
    std::optional<StoreEntry> entry =
        StoreEntryBuilder::buildInstalled({.package = *judged.result.accepted,
                                           .labels = *judged.labels,
                                           .fileBytes = copy.fileBytes,
                                           .today = m_means.clock.today()});
    if (!entry) {
        return Unexpected(ofTheStore({.code = AddonCode::StoreUnpublishable}));
    }
    entry->settings = SettingInheritanceBuilder::build(judged.result.accepted->manifest, *entry,
                                                       store.index().entries);
    return *std::move(entry);
}

PackageInstallCommand::Fault PackageInstallCommand::publishAndPlace(OpenStore& store,
                                                                    const StagedArrival& copy,
                                                                    const StoreEntry& entry) const {
    StoreIndexMemento former = store.index();
    if (const std::optional<PublishRefusal> refusal = store.publish(withLast(former, entry))) {
        return ofThePublish(*refusal, store.index());
    }
    Fault fault = placeCopy(store, copy, entry);
    if (fault && store.publish(std::move(former))) {
        log::write(log::Level::Warn,
                   "An add-on that could not be installed leaves the list at the next opening.");
    }
    return fault;
}

PackageInstallCommand::Fault PackageInstallCommand::placeCopy(const OpenStore& store,
                                                              const StagedArrival& copy,
                                                              const StoreEntry& entry) const {
    if (!store.lock().isStillAtItsName()) {
        return ofTheStore({.code = AddonCode::StoreLockMoved});
    }
    const PackagePlace place{.folder = PackageFolder::Packages, .name = nameOf(entry)};
    const FileChange moved =
        m_means.retries().run([&] { return store.folder().moveToFreeName(copy.name, place); });
    if (moved.outcome == FileChangeOutcome::NameTaken) {
        return ofTheStore({.code = AddonCode::StoreNameTaken});
    }
    if (!moved.isDone()) {
        return ofTheStore(withNumber(AddonCode::StoreUnwritable, moved.refusal));
    }
    if (const FileChange flushed = store.folder().flushFolder(StoreFolder::Packages);
        !flushed.isDone()) {
        log::warn("The folder of the installed add-on could not be flushed to the device ({}).",
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
    return std::nullopt;
}

} // namespace gdl
