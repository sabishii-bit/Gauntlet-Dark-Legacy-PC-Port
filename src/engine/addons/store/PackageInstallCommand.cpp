#include "engine/addons/store/PackageInstallCommand.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "engine/addons/Finding.h"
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
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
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

const StoreEntry* heldEntryOf(const StoreIndexMemento& index, const PackageId& package) {
    const auto held = std::ranges::find(index.entries, package, &StoreEntry::id);
    return held == index.entries.end() ? nullptr : &*held;
}

StoreEntry inPlaceOf(const StoreEntry& held, StoreEntry arriving) {
    StoreEntry entry =
        StoreEntryBuilder::buildProven(held, std::move(arriving.labels), IntakeDepth::Full);
    entry.fileBytes = arriving.fileBytes;
    if (held.state == StoredState::Received) {
        entry.state = StoredState::Installed;
        entry.adopted = false;
        entry.addedDay = arriving.addedDay;
    }
    return entry;
}

StoreIndexMemento withEntry(StoreIndexMemento index, const StoreEntry& entry) {
    const auto held = std::ranges::find(index.entries, entry.id, &StoreEntry::id);
    if (held != index.entries.end() && !held->removing) {
        *held = entry;
        return index;
    }
    if (held != index.entries.end()) {
        index.entries.erase(held);
    }
    index.entries.push_back(entry);
    return index;
}

void flushFolderOfPackages(const OpenStore& store, StoreFolder folder) {
    if (const FileChange flushed = store.folder().flushFolder(folder); !flushed.isDone()) {
        log::warn("The folder {} of an installed add-on could not be flushed to the device ({}).",
                  StoredNameAdapter::textOf(folder),
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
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
    if (const StoreEntry* const held = heldEntryOf(store.index(), entry->id)) {
        return installHeld(store, arrival, *entry, StoreEntry(*held));
    }
    return installNew(store, arrival, *entry);
}

Expected<InstalledPackage, PackageInstallRefusal>
PackageInstallCommand::installNew(OpenStore& store, StagedArrivalAdapter& arrival,
                                  const StoreEntry& entry) const {
    std::optional<PackageRefusal> unfit =
        ArrivalCapacityRuleChain::entryFault(store.index(), entry.id);
    if (!unfit) {
        unfit = nameFault(store, entry);
    }
    if (unfit) {
        return Unexpected(ofTheStore(*std::move(unfit)));
    }
    if (Fault fault = publishThenPlace(store, entry, {.from = arrival.staged()->name})) {
        return Unexpected(*std::move(fault));
    }
    arrival.release();
    return InstalledPackage{.id = entry.id, .changed = true};
}

Expected<InstalledPackage, PackageInstallRefusal>
PackageInstallCommand::installHeld(OpenStore& store, StagedArrivalAdapter& arrival,
                                   const StoreEntry& entry, const StoreEntry& held) const {
    const bool isInstalled = held.state == StoredState::Installed;
    const bool isTrustedNow = !isInstalled && !held.removing;
    const bool isSound = isProven(store, held);
    if (isSound && isInstalled && !held.removing && held.problem.empty()) {
        return InstalledPackage{.id = held.id};
    }
    Fault fault;
    if (isSound && isInstalled) {
        fault = publish(store, entry);
    } else if (const auto moving = movingToOwnName(store, nameOf(entry)); !moving) {
        fault = moving.error();
    } else if (isSound && isTrustedNow) {
        const PackagePlace received{.folder = PackageFolder::Received, .name = nameOf(held)};
        fault = publishThenPlace(store, entry, {.from = received, .moving = *moving});
    } else {
        fault = placeThenPublish(store, entry, arrival, *moving);
    }
    if (fault) {
        return Unexpected(*std::move(fault));
    }
    dropSecondCopy(store, entry);
    InstalledPackage installed{.id = entry.id, .changed = true};
    if (isTrustedNow) {
        installed.noteOnTheSource = Finding{.code = AddonCode::StoreNowTrusted};
    }
    return installed;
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
    const StoreEntry* const held = heldEntryOf(store.index(), entry->id);
    if (held != nullptr && held->addon != entry->addon) {
        return Unexpected(ofTheStore({.code = AddonCode::PackageCorrupt}));
    }
    const bool isHeld = held != nullptr && !held->removing;
    if (isHeld) {
        entry = inPlaceOf(*held, *std::move(entry));
    }
    if (!isHeld || held->state == StoredState::Received) {
        entry->settings = SettingInheritanceBuilder::build(judged.result.accepted->manifest, *entry,
                                                           store.index().entries);
    }
    return *std::move(entry);
}

bool PackageInstallCommand::isProven(const OpenStore& store, const StoreEntry& held) const {
    return StoredPackageRuleChain(store.folder(), m_means.judge, m_means.retries())
        .prove(held, IntakeDepth::Manifest)
        .proven.has_value();
}

Expected<PackageInstallCommand::Moving, PackageInstallRefusal>
PackageInstallCommand::movingToOwnName(const OpenStore& store, const StoredPackageName& name) {
    const PackageFolderListing packages = StoreFolderIterator::list(store.folder()).packages;
    if (!packages.isComplete()) {
        return Unexpected(
            ofTheStore(withNumber(AddonCode::StoreUnwritable, packages.folder.refusal)));
    }
    const StoredFile* const own = packages.packageNamed(StoredNameAdapter::textOf(name));
    if (own == nullptr) {
        return &StoreFolderFacade::moveToFreeName;
    }
    switch (own->look.presence) {
    case FilePresence::File:
    case FilePresence::NotLocal: return &StoreFolderFacade::replace;
    case FilePresence::Unreadable:
        return Unexpected(ofTheStore(withNumber(AddonCode::StoreUnwritable, own->look.refusal)));
    default: return Unexpected(ofTheStore({.code = AddonCode::StoreNameTaken}));
    }
}

PackageInstallCommand::Fault PackageInstallCommand::publish(OpenStore& store,
                                                            const StoreEntry& entry) {
    if (const std::optional<PublishRefusal> refusal =
            store.publish(withEntry(store.index(), entry))) {
        return ofThePublish(*refusal, store.index());
    }
    return std::nullopt;
}

PackageInstallCommand::Fault
PackageInstallCommand::publishThenPlace(OpenStore& store, const StoreEntry& entry,
                                        const ArrangedMove& move) const {
    StoreIndexMemento former = store.index();
    if (Fault unpublished = publish(store, entry)) {
        return unpublished;
    }
    Fault fault = place(store, nameOf(entry), move);
    if (fault && store.publish(std::move(former))) {
        log::write(log::Level::Warn, "An install could not be finished, and the next opening puts "
                                     "the list of add-ons right.");
    }
    return fault;
}

PackageInstallCommand::Fault PackageInstallCommand::placeThenPublish(OpenStore& store,
                                                                     const StoreEntry& entry,
                                                                     StagedArrivalAdapter& arrival,
                                                                     Moving moving) const {
    if (Fault fault =
            place(store, nameOf(entry), {.from = arrival.staged()->name, .moving = moving})) {
        return fault;
    }
    arrival.release();
    return publish(store, entry);
}

PackageInstallCommand::Fault PackageInstallCommand::place(const OpenStore& store,
                                                          const StoredPackageName& name,
                                                          const ArrangedMove& move) const {
    if (!store.lock().isStillAtItsName()) {
        return ofTheStore({.code = AddonCode::StoreLockMoved});
    }
    const PackagePlace place{.folder = PackageFolder::Packages, .name = name};
    const FileChange moved = m_means.retries().run(
        [&] { return std::invoke(move.moving, store.folder(), move.from, place); });
    if (moved.outcome == FileChangeOutcome::NameTaken) {
        return ofTheStore({.code = AddonCode::StoreNameTaken});
    }
    if (!moved.isDone()) {
        return ofTheStore(withNumber(AddonCode::StoreUnwritable, moved.refusal));
    }
    flushFolderOfPackages(store, StoreFolder::Packages);
    if (std::holds_alternative<PackagePlace>(move.from)) {
        flushFolderOfPackages(store, StoreFolder::Received);
    }
    return std::nullopt;
}

void PackageInstallCommand::dropSecondCopy(const OpenStore& store, const StoreEntry& entry) const {
    const PackagePlace second{.folder = PackageFolder::Received, .name = nameOf(entry)};
    const std::string fileName = StoredNameAdapter::textOf(second.name);
    const StoreFolderListing folders = StoreFolderIterator::list(store.folder());
    const StoredFile* const kept = folders.packages.packageNamed(fileName);
    const StoredFile* const dropped = folders.received.packageNamed(fileName);
    const bool isKept = kept != nullptr && kept->look.presence == FilePresence::File &&
                        kept->look.length == entry.fileBytes;
    if (!isKept || dropped == nullptr || dropped->look.presence != FilePresence::File ||
        !store.lock().isStillAtItsName()) {
        return;
    }
    const FileChange removed = m_means.retries().run([&] { return store.folder().remove(second); });
    if (removed.outcome == FileChangeOutcome::Refused) {
        log::warn("The former file {} of an installed add-on could not be deleted yet ({}).",
                  fileName, removed.refusal.value_or(SystemRefusal{}).number);
        return;
    }
    flushFolderOfPackages(store, StoreFolder::Received);
}

} // namespace gdl
