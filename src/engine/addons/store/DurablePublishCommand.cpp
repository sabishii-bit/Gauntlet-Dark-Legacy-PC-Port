#include "engine/addons/store/DurablePublishCommand.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

struct PublishedNames {
    IndexFile published;
    IndexFile pending;
    StoreRootFile publishedName;
    StoreRootFile pendingName;
};

constexpr std::array kNamesOfFiles{
    PublishedNames{.published = IndexFile::Current,
                   .pending = IndexFile::Pending,
                   .publishedName = StoreRootFile::Index,
                   .pendingName = StoreRootFile::PendingIndex},
    PublishedNames{.published = IndexFile::Earlier,
                   .pending = IndexFile::PendingEarlier,
                   .publishedName = StoreRootFile::EarlierIndex,
                   .pendingName = StoreRootFile::PendingEarlierIndex},
    PublishedNames{.published = IndexFile::Damaged,
                   .pending = IndexFile::Pending,
                   .publishedName = StoreRootFile::DamagedIndex,
                   .pendingName = StoreRootFile::PendingIndex}};

const PublishedNames& namesOf(PublishedFile file) {
    return kNamesOfFiles.at(std::to_underlying(file));
}

PublishRefusal unwritable(PublishStep step, const std::optional<SystemRefusal>& refusal) {
    return {.code = AddonCode::StoreUnwritable, .step = step, .refusal = refusal};
}

PublishRefusal nameTaken(PublishStep step) {
    return {.code = AddonCode::StoreNameTaken, .step = step};
}

std::optional<FileLook> lookUnder(const std::vector<ListedName>& names, StoreRootFile file) {
    const std::filesystem::path wanted(StoredNameAdapter::textOf(file));
    const auto listed = std::ranges::find(names, wanted, &ListedName::name);
    return listed == names.end() ? std::nullopt : std::optional(listed->look);
}

bool mayBeReplaced(FilePresence presence) {
    return presence == FilePresence::File || presence == FilePresence::NotLocal ||
           presence == FilePresence::Absent;
}

} // namespace

DurablePublishCommand::DurablePublishCommand(const StoreFolderFacade& folder,
                                             RefusalRetryStrategy retries,
                                             PublishedFile file) noexcept
    : m_folder(folder), m_retries(retries), m_file(file) {}

std::optional<PublishRefusal> DurablePublishCommand::execute(std::string_view text) const {
    const std::vector<u8> bytes(text.begin(), text.end());
    const IndexFile pending = namesOf(m_file).pending;
    if (const std::optional<PublishRefusal> refusal = clearNames()) {
        return refusal;
    }
    StoreFileCreation created = m_retries.run([&] { return m_folder.create(pending); });
    if (created.file == nullptr) {
        return created.change.outcome == FileChangeOutcome::NameTaken
                   ? nameTaken(PublishStep::CreatePending)
                   : unwritable(PublishStep::CreatePending, created.change.refusal);
    }
    std::optional<PublishRefusal> refusal = writeWhole(std::move(created.file), bytes);
    if (!refusal) {
        refusal = replacePublished();
    }
    if (refusal) {
        m_retries.run([&] { return m_folder.remove(pending); });
        return refusal;
    }
    if (const FileChange flushed = m_folder.flushRoot(); !flushed.isDone()) {
        log::warn("The list of add-ons is written, but its folder could not be flushed to the "
                  "device ({}).",
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
    return std::nullopt;
}

std::optional<PublishRefusal> DurablePublishCommand::clearNames() const {
    const PublishedNames& names = namesOf(m_file);
    const FolderLook root = m_folder.listRoot();
    if (!root.isComplete()) {
        return unwritable(PublishStep::ListRoot, root.folder.refusal);
    }
    if (const std::optional<FileLook> listed = lookUnder(root.names, names.publishedName)) {
        if (!mayBeReplaced(listed->presence)) {
            return unwritable(PublishStep::LookAtName, listed->refusal);
        }
    } else {
        const FileLook found = m_folder.look(names.published);
        switch (found.presence) {
        case FilePresence::Absent: break;
        case FilePresence::FolderAbsent:
        case FilePresence::Unreadable: return unwritable(PublishStep::LookAtName, found.refusal);
        default: return nameTaken(PublishStep::LookAtName);
        }
    }
    const std::optional<FileLook> left = lookUnder(root.names, names.pendingName);
    if (left && left->presence == FilePresence::Folder) {
        return unwritable(PublishStep::ClearPending, std::nullopt);
    }
    if (left) {
        const FileChange removed = m_retries.run([&] { return m_folder.remove(names.pending); });
        if (removed.outcome == FileChangeOutcome::Refused) {
            return unwritable(PublishStep::ClearPending, removed.refusal);
        }
    }
    return std::nullopt;
}

std::optional<PublishRefusal> DurablePublishCommand::replacePublished() const {
    const PublishedNames& names = namesOf(m_file);
    const FileChange replaced =
        m_retries.run([&] { return m_folder.replace(names.pending, names.published); });
    return replaced.isDone() ? std::nullopt
                             : std::optional(unwritable(PublishStep::Replace, replaced.refusal));
}

std::optional<PublishRefusal>
DurablePublishCommand::writeWhole(std::unique_ptr<WritableStoreFile> file,
                                  std::span<const u8> bytes) {
    std::optional<PublishRefusal> refusal;
    if (const FileChange written = file->write(bytes); !written.isDone()) {
        refusal = unwritable(PublishStep::Write, written.refusal);
    } else if (const FileChange flushed = file->flush(); !flushed.isDone()) {
        refusal = unwritable(PublishStep::Flush, flushed.refusal);
    }
    const FileChange closed = file->close();
    if (!refusal && !closed.isDone()) {
        refusal = unwritable(PublishStep::Close, closed.refusal);
    }
    return refusal;
}

} // namespace gdl
