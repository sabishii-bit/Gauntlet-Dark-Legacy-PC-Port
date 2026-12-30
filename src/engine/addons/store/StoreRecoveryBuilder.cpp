#include "engine/addons/store/StoreRecoveryBuilder.h"

#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <new>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderRuleChain.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/StoreEntryBuilder.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/addons/store/StoredPackageSourceAdapter.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

constexpr IntakeDepth kRecoveryDepth = IntakeDepth::Definitions;

std::string_view spellingOf(AddonCode code) {
    return AddonCodeFlyweight::row(code).spelling;
}

bool cannotBeJudgedNow(AddonCode code) {
    return AddonCodeFlyweight::row(code).failureReason.has_value();
}

std::string textOf(const PackagePlace& place) {
    const StoreFolder folder =
        place.folder == PackageFolder::Packages ? StoreFolder::Packages : StoreFolder::Received;
    return std::string(StoredNameAdapter::textOf(folder)) + "/" +
           StoredNameAdapter::textOf(place.name);
}

StoredPackageName nameOf(const StoreEntry& entry) {
    return StoredNameAdapter::packageName(entry.addon, entry.id);
}

bool isFull(const StoreIndexMemento& index) {
    return index.entries.size() >= StoreLimits::kMostEntries;
}

bool holdsIdOrName(const StoreIndexMemento& index, const StoreEntry& entry) {
    return std::ranges::any_of(index.entries, [&](const StoreEntry& listed) {
        return listed.id == entry.id || nameOf(listed) == nameOf(entry);
    });
}

bool hasOneSwitchedOn(const StoreIndexMemento& index, const StoredAddonId& addon) {
    return std::ranges::any_of(index.entries, [&](const StoreEntry& listed) {
        return listed.enabled && !listed.removing && listed.addon == addon;
    });
}

StoreEntry* liveEntryOf(StoreIndexMemento& index, const StoredPackageName& package) {
    const auto found = std::ranges::find_if(index.entries, [&](const StoreEntry& entry) {
        return !entry.removing && nameOf(entry) == package;
    });
    return found == index.entries.end() ? nullptr : &*found;
}

bool isRefused(AddonCode code) {
    return code != AddonCode::PackageAdopted && code != AddonCode::PackageMissing &&
           !cannotBeJudgedNow(code);
}

void forget(StoreEntry& entry, std::initializer_list<AddonCode> problems) {
    if (std::ranges::contains(problems, entry.problem, spellingOf)) {
        entry.problem.clear();
    }
}

void forgetRefusedMoves(FolderReconciliation& reconciled) {
    for (const StoredPackageName& name : reconciled.toMoveToReceived) {
        if (StoreEntry* const entry = liveEntryOf(reconciled.index, name)) {
            forget(*entry, {AddonCode::PackageUnreadable});
        }
    }
}

void markUnmoved(StoreIndexMemento& index, std::span<const StoredPackageName> unmoved) {
    for (const StoredPackageName& name : unmoved) {
        if (StoreEntry* const entry = liveEntryOf(index, name)) {
            entry->problem = spellingOf(AddonCode::PackageUnreadable);
        }
    }
}

std::vector<StoreEntry> entriesOfFilesAndBrokenEntries(std::vector<StoreEntry> earlier,
                                                       const std::vector<UnlistedPackage>& unlisted,
                                                       const IndexReading& reading) {
    std::erase_if(earlier, [&](StoreEntry& entry) {
        const bool isOfABrokenEntry = std::ranges::contains(
            reading.droppedIdentities, StoreEntryIdentity{.id = entry.id, .addon = entry.addon});
        entry.enabled = entry.enabled && isOfABrokenEntry;
        return !isOfABrokenEntry &&
               !std::ranges::contains(unlisted, nameOf(entry), [](const UnlistedPackage& package) {
                   return package.place.name;
               });
    });
    return earlier;
}

bool bringBack(StoreIndexMemento& index, std::vector<StoreEntry> returning) {
    for (StoreEntry& entry : returning) {
        if (holdsIdOrName(index, entry)) {
            continue;
        }
        if (isFull(index)) {
            return false;
        }
        entry.enabled = entry.enabled && !hasOneSwitchedOn(index, entry.addon);
        index.entries.push_back(std::move(entry));
    }
    return true;
}

std::vector<UnlistedPackage> strangersIn(const std::vector<UnlistedPackage>& unlisted) {
    std::vector<UnlistedPackage> strangers;
    std::optional<StoredPackageName> former;
    for (const UnlistedPackage& package : unlisted) {
        if (former == package.place.name) {
            log::warn("The file {} stays where it is, because its name is taken in the other "
                      "folder.",
                      textOf(package.place));
            continue;
        }
        former = package.place.name;
        if (StoreFolderIterator::isFileOrLink(package.look) ||
            package.look.presence == FilePresence::Unreadable) {
            strangers.push_back(package);
        }
    }
    return strangers;
}

void noteLeftOutside(usize files) {
    log::warn("The list of add-ons is full. {} more files stay without an entry.", files);
}

void noteStranger(const UnlistedPackage& stranger, AddonCode code) {
    if (code == AddonCode::PackageAdopted) {
        log::info("The file {} had no entry and is taken in as received ({}).",
                  textOf(stranger.place), spellingOf(code));
    } else {
        log::warn("The file {} has no entry and is left alone ({}).", textOf(stranger.place),
                  spellingOf(code));
    }
}

void tellRefusedFlush(const FileChange& flushed) {
    if (!flushed.isDone()) {
        log::warn("A folder of add-ons could not be flushed to the device ({}).",
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
}

AddonCode codeOf(FilePresence presence) {
    switch (presence) {
    case FilePresence::Folder:
    case FilePresence::Link:
    case FilePresence::Other: return AddonCode::PackageNotRegular;
    case FilePresence::NotLocal: return AddonCode::PackageNotLocal;
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return AddonCode::PackageMissing;
    case FilePresence::File:
    case FilePresence::Unreadable: break;
    }
    return AddonCode::PackageUnreadable;
}

StoreRecovery incompleteRebuild() {
    return {.index = {}, .dropped = {}, .code = AddonCode::StoreIncomplete};
}

} // namespace

StoreRecoveryBuilder::StoreRecoveryBuilder(const RecoveryMeans& means)
    : m_folder(means.folder), m_clock(means.clock), m_lock(means.lock),
      m_retries(means.clock, means.patience), m_proof(means.folder, means.judge, m_retries),
      m_earlier(means.folder, m_retries, means.lock, means.game),
      m_publish(means.folder, m_retries, means.lock, means.game),
      m_damagedCopy(means.folder, m_retries, PublishedFile::DamagedIndex) {}

StoreRecovery StoreRecoveryBuilder::recover(const IndexLoading& loaded, StoreIndexMemento swept,
                                            const std::stop_token& stop) const {
    if (loaded.code()) {
        return {.index = {}, .dropped = {}, .code = loaded.code()};
    }
    const bool hasNoIndex =
        loaded.standing == IndexStanding::Lost || loaded.standing == IndexStanding::Damaged;
    return hasNoIndex ? rebuild(loaded, stop) : repair(loaded, std::move(swept), stop);
}

StoreRecovery StoreRecoveryBuilder::repair(const IndexLoading& loaded, StoreIndexMemento swept,
                                           const std::stop_token& stop) const {
    const IndexReading& reading = loaded.reading;
    const StoreFolderListing folders = StoreFolderIterator::list(m_folder);
    FolderReconciliation reconciled = FolderRuleChain::reconcile(folders, std::move(swept));
    StoreRecovery recovery{.index = {}, .dropped = reconciled.dropped};
    if (reconciled.code) {
        log::warn("A folder of add-ons could not be listed, and what lies in it stays as it was "
                  "({}).",
                  spellingOf(*reconciled.code));
    }
    if (!reconciled.unlisted.empty() || !reading.droppedIdentities.empty()) {
        std::optional<std::vector<StoreEntry>> earlier = m_earlier.provenEntries(m_clock.today());
        recovery.stillNeedsEarlierList = !earlier.has_value();
        if (earlier) {
            const usize standing = reconciled.index.entries.size();
            recovery.stillNeedsEarlierList = !bringBack(
                reconciled.index,
                entriesOfFilesAndBrokenEntries(*std::move(earlier), reconciled.unlisted, reading));
            reconciled = FolderRuleChain::reconcile(folders, std::move(reconciled.index));
            recovery.restored = reconciled.index.entries.size() - standing;
        }
    }
    forgetRefusedMoves(reconciled);
    const std::vector<SecondCopy> copies = settleCopies(reconciled, folders, stop);
    if (reading.dropped > 0 || reconciled.index != reading.index) {
        if (reading.dropped > 0) {
            copyDamagedIndex(loaded.text);
        }
        StoreIndexMemento published;
        recovery.refusal = m_publish.execute(reconciled.index, published);
    }
    recovery.index = std::move(reconciled.index);
    if (recovery.refusal) {
        return recovery;
    }
    if (reading.dropped > 0) {
        recovery.note = Finding{.code = AddonCode::StoreRepaired,
                                .values = {RefusalValue::ofInteger(reading.dropped)}};
    }
    removeCopies(copies);
    std::vector<StoredPackageName> unmoved = moveToReceived(reconciled.toMoveToReceived);
    if (!recovery.stillNeedsEarlierList) {
        std::ranges::move(adoptOneByOne(recovery, strangersIn(reconciled.unlisted), stop),
                          std::back_inserter(unmoved));
    }
    markUnmoved(recovery.index, unmoved);
    return recovery;
}

std::vector<StoredPackageName>
StoreRecoveryBuilder::adoptOneByOne(StoreRecovery& recovery,
                                    const std::vector<UnlistedPackage>& strangers,
                                    const std::stop_token& stop) const {
    std::vector<StoredPackageName> unmoved;
    for (auto stranger = strangers.begin(); stranger != strangers.end() && !stop.stop_requested();
         ++stranger) {
        if (isFull(recovery.index)) {
            noteLeftOutside(static_cast<usize>(strangers.end() - stranger));
            break;
        }
        JudgedStranger judged = judge(*stranger, recovery.index, stop);
        noteStranger(*stranger, judged.code);
        if (!judged.entry) {
            recovery.refused += isRefused(judged.code) ? 1 : 0;
            continue;
        }
        StoreIndexMemento wanted = recovery.index;
        wanted.entries.push_back(*std::move(judged.entry));
        recovery.refusal = m_publish.execute(std::move(wanted), recovery.index);
        if (recovery.refusal) {
            break;
        }
        ++recovery.adopted;
        if (stranger->place.folder == PackageFolder::Packages) {
            std::ranges::move(moveToReceived(std::span(&stranger->place.name, 1)),
                              std::back_inserter(unmoved));
        }
    }
    return unmoved;
}

StoreRecovery StoreRecoveryBuilder::rebuild(const IndexLoading& loaded,
                                            const std::stop_token& stop) const {
    const StoreFolderListing folders = StoreFolderIterator::list(m_folder);
    if (FolderRuleChain::reconcile(folders, {}).code) {
        return incompleteRebuild();
    }
    std::optional<std::vector<StoreEntry>> earlier = m_earlier.provenEntries(m_clock.today());
    if (!earlier) {
        return incompleteRebuild();
    }
    StoreIndexMemento index;
    bringBack(index, *std::move(earlier));
    FolderReconciliation reconciled = FolderRuleChain::reconcile(folders, std::move(index));
    forgetRefusedMoves(reconciled);
    StoreRecovery recovery{.index = {}, .dropped = {}, .restored = reconciled.index.entries.size()};
    const std::vector<SecondCopy> copies = settleCopies(reconciled, folders, stop);
    const std::vector<UnlistedPackage> strangers = strangersIn(reconciled.unlisted);
    for (auto stranger = strangers.begin(); stranger != strangers.end(); ++stranger) {
        if (isFull(reconciled.index)) {
            noteLeftOutside(static_cast<usize>(strangers.end() - stranger));
            break;
        }
        JudgedStranger judged = judge(*stranger, reconciled.index, stop);
        noteStranger(*stranger, judged.code);
        if (cannotBeJudgedNow(judged.code)) {
            return incompleteRebuild();
        }
        recovery.refused += isRefused(judged.code) ? 1 : 0;
        if (judged.entry) {
            reconciled.index.entries.push_back(*std::move(judged.entry));
            ++recovery.adopted;
            if (stranger->place.folder == PackageFolder::Packages) {
                reconciled.toMoveToReceived.push_back(stranger->place.name);
            }
        }
    }
    if (stop.stop_requested()) {
        return incompleteRebuild();
    }
    if (loaded.text.size() > StoreLimits::kMostIndexBytes) {
        setDamagedIndexAside();
    } else if (loaded.standing == IndexStanding::Damaged) {
        copyDamagedIndex(loaded.text);
    }
    recovery.refusal = m_publish.execute(std::move(reconciled.index), recovery.index);
    if (recovery.refusal) {
        return recovery;
    }
    recovery.note = Finding{.code = AddonCode::StoreRebuilt,
                            .values = {RefusalValue::ofInteger(recovery.restored),
                                       RefusalValue::ofInteger(recovery.adopted),
                                       RefusalValue::ofInteger(recovery.refused)}};
    removeCopies(copies);
    markUnmoved(recovery.index, moveToReceived(reconciled.toMoveToReceived));
    return recovery;
}

StoreRecoveryBuilder::JudgedStranger
StoreRecoveryBuilder::judge(const UnlistedPackage& stranger, const StoreIndexMemento& index,
                            const std::stop_token& stop) const {
    const PackagePlace& place = stranger.place;
    const HashedFile hashed = hash(place, stranger.look, stop);
    if (!hashed.id) {
        return {.code = hashed.code};
    }
    StoreEntry named(*hashed.id, place.name.addon);
    named.fileBytes = hashed.bytes;
    named.state =
        place.folder == PackageFolder::Packages ? StoredState::Installed : StoredState::Received;
    if (nameOf(named) != place.name) {
        return {.code = AddonCode::PackageCorrupt};
    }
    if (holdsIdOrName(index, named)) {
        return {.code = AddonCode::StoreNameTaken};
    }
    const StoredPackageProof proof = m_proof.prove(named, kRecoveryDepth, stop);
    if (!proof.proven) {
        return {.code = proof.refusal ? proof.refusal->code : AddonCode::PackageUnreadable};
    }
    std::optional<StoreEntry> adopted =
        StoreEntryBuilder::buildAdopted({.package = *proof.proven->package,
                                         .labels = proof.proven->labels,
                                         .fileBytes = hashed.bytes,
                                         .today = m_clock.today()});
    return adopted ? JudgedStranger{.entry = std::move(adopted)}
                   : JudgedStranger{.code = AddonCode::StoreUnpublishable};
}

StoreRecoveryBuilder::HashedFile StoreRecoveryBuilder::hash(const PackagePlace& place,
                                                            const FileLook& listed,
                                                            const std::stop_token& stop) const {
    if (listed.presence != FilePresence::File) {
        return {.code = codeOf(listed.presence)};
    }
    try {
        return hashOpened(place, stop);
    } catch (const std::bad_alloc&) {
        return {.code = AddonCode::IntakeMemory};
    } catch (...) {
        return {.code = AddonCode::IntakeInternal};
    }
}

StoreRecoveryBuilder::HashedFile
StoreRecoveryBuilder::hashOpened(const PackagePlace& place, const std::stop_token& stop) const {
    const StoreFileOpening opening = m_retries.run([&] { return m_folder.open(place); });
    if (opening.file == nullptr) {
        return {.code = codeOf(opening.found.presence)};
    }
    const u64 bytes = opening.file->length();
    if (bytes > StoreLimits::kMostPackageBytes) {
        return {.code = AddonCode::FileTooLarge};
    }
    StoredPackageSourceAdapter source(*opening.file, m_retries, stop);
    PackageWindowIterator windows(source, StoreLimits::kMostPackageBytes, std::nullopt);
    PackageIdentity identity;
    std::optional<PackageRefusal> refusal = windows.toFirst();
    refusal = std::move(windows).conclude(std::move(refusal), identity);
    return refusal ? HashedFile{.code = refusal->code}
                   : HashedFile{.id = identity.id, .bytes = bytes};
}

std::vector<StoreRecoveryBuilder::SecondCopy>
StoreRecoveryBuilder::settleCopies(FolderReconciliation& reconciled,
                                   const StoreFolderListing& folders,
                                   const std::stop_token& stop) const {
    std::vector<SecondCopy> proven;
    for (const StoredPackageName& name : reconciled.copiesInReceived) {
        StoreEntry* const entry = liveEntryOf(reconciled.index, name);
        const StoredFile* const own =
            folders.packages.packageNamed(StoredNameAdapter::textOf(name));
        if (entry == nullptr || own == nullptr) {
            continue;
        }
        const PackagePlace place{.folder = PackageFolder::Packages, .name = name};
        const HashedFile hashed = hash(place, own->look, stop);
        if (hashed.id == entry->id) {
            forget(*entry, {AddonCode::PackageCorrupt, AddonCode::PackageUnreadable});
            proven.push_back({.name = name, .provenBytes = hashed.bytes});
            continue;
        }
        if (!hashed.id && cannotBeJudgedNow(hashed.code)) {
            log::warn("The file {} cannot be judged now, so its second copy stays ({}).",
                      textOf(place), spellingOf(hashed.code));
            continue;
        }
        StoreEntry ofTheCopy = *entry;
        ofTheCopy.state = StoredState::Received;
        ofTheCopy.enabled = false;
        ofTheCopy.problem.clear();
        if (m_proof.prove(ofTheCopy, kRecoveryDepth, stop).proven) {
            log::warn("The file {} is not the package of its entry. The copy in the folder of "
                      "received add-ons takes its place, switched off.",
                      textOf(place));
            *entry = std::move(ofTheCopy);
        } else if (own->look.presence == FilePresence::File) {
            entry->problem = spellingOf(AddonCode::PackageCorrupt);
        }
    }
    return proven;
}

void StoreRecoveryBuilder::copyDamagedIndex(std::string_view text) const {
    if (!m_lock.isStillAtItsName()) {
        return;
    }
    if (const std::optional<PublishRefusal> refusal = m_damagedCopy.execute(text)) {
        log::warn("The damaged list of add-ons could not be kept for a later look ({}, {}).",
                  spellingOf(refusal->code), refusal->refusal.value_or(SystemRefusal{}).number);
    }
}

void StoreRecoveryBuilder::setDamagedIndexAside() const {
    if (!m_lock.isStillAtItsName() || !isNameOfDamagedIndexOurs()) {
        return;
    }
    const FileChange set =
        m_retries.run([&] { return m_folder.replace(IndexFile::Current, IndexFile::Damaged); });
    if (!set.isDone()) {
        log::warn("The damaged list of add-ons could not be set aside ({}).",
                  set.refusal.value_or(SystemRefusal{}).number);
    }
}

bool StoreRecoveryBuilder::isNameOfDamagedIndexOurs() const {
    const FolderLook root = m_folder.listRoot();
    const std::filesystem::path wanted(StoredNameAdapter::textOf(StoreRootFile::DamagedIndex));
    const auto listed = std::ranges::find(root.names, wanted, &ListedName::name);
    const FilePresence presence = listed == root.names.end()
                                      ? m_folder.look(IndexFile::Damaged).presence
                                      : listed->look.presence;
    const bool isOurs = root.isComplete() &&
                        (presence == FilePresence::Absent ||
                         (listed != root.names.end() &&
                          (presence == FilePresence::File || presence == FilePresence::NotLocal)));
    if (!isOurs) {
        log::warn("The damaged list of add-ons is not set aside, because its name is taken.");
    }
    return isOurs;
}

std::vector<StoredPackageName>
StoreRecoveryBuilder::moveToReceived(std::span<const StoredPackageName> packages) const {
    std::vector<StoredPackageName> unmoved(packages.begin(), packages.end());
    if (packages.empty() || !m_lock.isStillAtItsName() || !hasReceivedFolder()) {
        return unmoved;
    }
    std::erase_if(unmoved, [&](const StoredPackageName& name) {
        const PackagePlace from{.folder = PackageFolder::Packages, .name = name};
        const PackagePlace to{.folder = PackageFolder::Received, .name = name};
        const FileChange moved = m_retries.run([&] { return m_folder.moveToFreeName(from, to); });
        if (!moved.isDone()) {
            log::warn("The file {} could not be moved to the folder of received add-ons ({}).",
                      textOf(from), moved.refusal.value_or(SystemRefusal{}).number);
        }
        return moved.isDone();
    });
    tellRefusedFlush(m_folder.flushFolder(StoreFolder::Received));
    tellRefusedFlush(m_folder.flushFolder(StoreFolder::Packages));
    return unmoved;
}

bool StoreRecoveryBuilder::hasReceivedFolder() const {
    const FileLook found = m_folder.look(StoreFolder::Received);
    if (found.presence == FilePresence::Folder) {
        return true;
    }
    if (found.presence != FilePresence::Absent) {
        return false;
    }
    const FileChange made = m_folder.makeFolder(StoreFolder::Received);
    if (!made.isDone()) {
        log::warn("The folder of received add-ons could not be made ({}).",
                  made.refusal.value_or(SystemRefusal{}).number);
        return false;
    }
    tellRefusedFlush(m_folder.flushRoot());
    return true;
}

void StoreRecoveryBuilder::removeCopies(std::span<const SecondCopy> copies) const {
    for (const SecondCopy& copy : copies) {
        const std::string name = StoredNameAdapter::textOf(copy.name);
        const StoreFolderListing now = StoreFolderIterator::list(m_folder);
        const StoredFile* const kept = now.packages.packageNamed(name);
        const StoredFile* const second = now.received.packageNamed(name);
        const bool isKept = kept != nullptr && kept->look.presence == FilePresence::File &&
                            kept->look.length == copy.provenBytes;
        const bool isAFile = second != nullptr && second->look.presence == FilePresence::File;
        if (!isKept || !isAFile || !m_lock.isStillAtItsName()) {
            continue;
        }
        const PackagePlace place{.folder = PackageFolder::Received, .name = copy.name};
        const FileChange removed = m_retries.run([&] { return m_folder.remove(place); });
        if (removed.outcome == FileChangeOutcome::Refused) {
            log::warn("The second copy {} could not be deleted ({}).", textOf(place),
                      removed.refusal.value_or(SystemRefusal{}).number);
        }
    }
}

} // namespace gdl
