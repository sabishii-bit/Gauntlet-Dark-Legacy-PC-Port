#include "engine/addons/store/EarlierGenerationProxy.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

struct EarlierFile {
    FileLook found;
    std::optional<std::string> text = std::nullopt;
};

PublishRefusal unwritable(PublishStep step, const std::optional<SystemRefusal>& refusal) {
    return {.code = AddonCode::StoreUnwritable, .step = step, .refusal = refusal};
}

PublishRefusal lockMoved() {
    return {.code = AddonCode::StoreLockMoved, .step = PublishStep::CompareLock};
}

FilePresence presenceOfTheEarlierList(const FolderLook& root) {
    const std::filesystem::path wanted(StoredNameAdapter::textOf(StoreRootFile::EarlierIndex));
    const auto listed = std::ranges::find(root.names, wanted, &ListedName::name);
    return listed == root.names.end() ? FilePresence::Absent : listed->look.presence;
}

bool mayGiveAList(FilePresence presence) {
    return presence == FilePresence::File || presence == FilePresence::NotLocal ||
           presence == FilePresence::Unreadable;
}

EarlierFile readWhole(const StoreFolderFacade& folder) {
    const StoreFileOpening opening = folder.open(IndexFile::Earlier);
    if (opening.file == nullptr) {
        return {.found = opening.found};
    }
    if (opening.file->length() > StoreLimits::kMostIndexBytes) {
        return {.found = opening.found, .text = std::string()};
    }
    std::vector<u8> bytes(static_cast<usize>(opening.file->length()));
    const FileReading reading = opening.file->readAt(0, bytes);
    if (reading.outcome != FileReadOutcome::Whole) {
        return {.found = {
                    .presence = FilePresence::Unreadable, .length = 0, .refusal = reading.refusal}};
    }
    return {.found = opening.found, .text = std::string(bytes.begin(), bytes.end())};
}

bool isOfPackage(const StoreEntry& entry, const StoredPackageName& package) {
    return StoredNameAdapter::packageName(entry.addon, entry.id) == package;
}

bool strikeFrom(std::vector<StoreEntry>& entries, const StoredPackageName& package) {
    return std::erase_if(entries,
                         [&](const StoreEntry& entry) { return isOfPackage(entry, package); }) > 0;
}

bool switchOffIn(std::vector<StoreEntry>& entries, const StoredPackageName& package) {
    bool isChanged = false;
    for (StoreEntry& entry : entries) {
        if (entry.enabled && isOfPackage(entry, package)) {
            entry.enabled = false;
            isChanged = true;
        }
    }
    return isChanged;
}

} // namespace

bool OpenedIndex::neededNoHelp() const noexcept {
    return verdict == IndexVerdict::Sound && dropped == 0 && restored == 0 && adopted == 0;
}

EarlierGenerationProxy::EarlierGenerationProxy(const StoreFolderFacade& folder,
                                               RefusalRetryStrategy retries,
                                               const HeldStoreLock& lock,
                                               const VersionNumbers& game) noexcept
    : m_folder(folder), m_retries(retries), m_publish(folder, retries, PublishedFile::EarlierIndex),
      m_lock(lock), m_game(game) {}

std::optional<std::vector<StoreEntry>> EarlierGenerationProxy::provenEntries(u32 today) const {
    const EarlierText earlier = read();
    if (earlier.refusal) {
        return std::nullopt;
    }
    if (!earlier.bytes) {
        return std::vector<StoreEntry>{};
    }
    IndexReading reading = StoreIndexReadBuilder::build(*earlier.bytes, m_game, today);
    if (reading.verdict == IndexVerdict::Unreadable) {
        return std::nullopt;
    }
    std::erase_if(reading.index.entries, [](const StoreEntry& entry) { return entry.removing; });
    return std::move(reading.index.entries);
}

void EarlierGenerationProxy::keep(const OpenedIndex& opened) const {
    if (!opened.neededNoHelp() || read().bytes == opened.text) {
        return;
    }
    if (const std::optional<PublishRefusal> refusal = publish(opened.text)) {
        log::warn("The earlier list of add-ons could not be renewed ({}, {}).",
                  AddonCodeFlyweight::row(refusal->code).spelling,
                  refusal->refusal.value_or(SystemRefusal{}).number);
    }
}

std::optional<PublishRefusal>
EarlierGenerationProxy::strike(const StoredPackageName& package) const {
    return rewrite(strikeFrom, package);
}

std::optional<PublishRefusal>
EarlierGenerationProxy::switchOff(const StoredPackageName& package) const {
    return rewrite(switchOffIn, package);
}

EarlierGenerationProxy::EarlierText EarlierGenerationProxy::read() const {
    const FolderLook root = m_folder.listRoot();
    if (!root.isComplete()) {
        return {.refusal = unwritable(PublishStep::ListRoot, root.folder.refusal)};
    }
    const FilePresence listed = presenceOfTheEarlierList(root);
    if (!mayGiveAList(listed)) {
        return {};
    }
    if (listed == FilePresence::NotLocal) {
        return {.refusal = unwritable(PublishStep::LookAtName, std::nullopt)};
    }
    EarlierFile earlier = m_retries.run([&] { return readWhole(m_folder); });
    if (!earlier.text && mayGiveAList(earlier.found.presence)) {
        return {.refusal = unwritable(PublishStep::LookAtName, earlier.found.refusal)};
    }
    return {.bytes = std::move(earlier.text)};
}

std::optional<PublishRefusal> EarlierGenerationProxy::publish(std::string_view text) const {
    return m_lock.isStillAtItsName() ? m_publish.execute(text) : lockMoved();
}

std::optional<PublishRefusal>
EarlierGenerationProxy::rewrite(EntryEdit edit, const StoredPackageName& package) const {
    const EarlierText earlier = read();
    if (earlier.refusal) {
        return earlier.refusal->step == PublishStep::ListRoot ? earlier.refusal
                                                              : removeInstead(*earlier.refusal);
    }
    if (!earlier.bytes) {
        return std::nullopt;
    }
    IndexReading reading =
        StoreIndexReadBuilder::build(*earlier.bytes, m_game, StoreLimits::kLatestDay);
    if (reading.verdict == IndexVerdict::Unreadable) {
        return removeInstead(unwritable(PublishStep::LookAtName, std::nullopt));
    }
    if (!edit(reading.index.entries, package)) {
        return std::nullopt;
    }
    const std::optional<std::string> text = StoreIndexTextBuilder::build(reading.index);
    if (!text || text->size() > StoreLimits::kMostIndexBytes) {
        return removeInstead(unwritable(PublishStep::BuildText, std::nullopt));
    }
    const std::optional<PublishRefusal> refusal = publish(*text);
    return refusal ? removeInstead(*refusal) : std::nullopt;
}

std::optional<PublishRefusal>
EarlierGenerationProxy::removeInstead(const PublishRefusal& reason) const {
    if (!m_lock.isStillAtItsName()) {
        return lockMoved();
    }
    const FolderLook root = m_folder.listRoot();
    if (!root.isComplete()) {
        return unwritable(reason.step, reason.refusal ? reason.refusal : root.folder.refusal);
    }
    if (mayGiveAList(presenceOfTheEarlierList(root))) {
        const FileChange removed =
            m_retries.run([&] { return m_folder.remove(IndexFile::Earlier); });
        if (removed.outcome == FileChangeOutcome::Refused) {
            return unwritable(reason.step, reason.refusal ? reason.refusal : removed.refusal);
        }
    }
    log::warn("The earlier list of add-ons could not be changed ({}) and was removed.",
              reason.refusal.value_or(SystemRefusal{}).number);
    return std::nullopt;
}

} // namespace gdl
