#include "engine/addons/store/PackageExportCommand.h"

#include <algorithm>
#include <array>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/addons/store/StoredPackageSourceAdapter.h"
#include "engine/core/Expected.h"
#include "engine/core/Log.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/FolderAncestryVisitor.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

constexpr SystemRefusal kHeldRefusal{
    .number =
        std::ranges::find(kRefusalNumbers, RefusalMeaning::Held, &RefusalNumber::meaning)->number};

PackageRefusal withNumber(AddonCode code, const std::optional<SystemRefusal>& refusal) {
    PackageRefusal reason{.code = code};
    if (refusal.has_value()) {
        reason.values.front() = RefusalValue::ofInteger(refusal->number);
    }
    return reason;
}

PackageExportRefusal ofTheStore(PackageRefusal reason) {
    return {.reason = std::move(reason)};
}

PackageExportRefusal ofTheTarget(PackageRefusal reason) {
    return {.reason = std::move(reason), .isAboutTheTarget = true};
}

PackageExportRefusal ofTheRoot(const StoreRootRefusal& refusal) {
    return ofTheStore(withNumber(refusal.code, refusal.refusal));
}

PackageExportRefusal nameIsTaken() {
    return ofTheTarget({.code = AddonCode::StoreTargetExists});
}

PackageExportRefusal unwritable(const std::optional<SystemRefusal>& refusal) {
    return ofTheTarget(withNumber(AddonCode::PackOutput, refusal.value_or(SystemRefusal{})));
}

PackageExportRefusal notMade(const FileChange& change) {
    return change.outcome == FileChangeOutcome::NameTaken ? nameIsTaken()
                                                          : unwritable(change.refusal);
}

PackageExportRefusal unknown(std::string_view word, const EntryWordRefusal& refusal) {
    PackageRefusal reason{.code = refusal.code, .values = {RefusalValue::ofText(word)}};
    if (refusal.code == AddonCode::StoreAmbiguousId) {
        reason.values.at(1) = RefusalValue::ofInteger(refusal.found);
    }
    return ofTheStore(std::move(reason));
}

PackageExportRefusal ofTheCondition(const StoreView& view) {
    PackageExportRefusal refusal =
        ofTheStore(withNumber(view.code.value_or(AddonCode::StoreIndexUnreadable), view.refusal));
    refusal.neededGame = view.neededGame;
    return refusal;
}

FileChange changeOfUse(const FileLockProbe& probe) {
    return probe.held ? FileChange{.outcome = FileChangeOutcome::Refused, .refusal = kHeldRefusal}
                      : FileChange{};
}

SystemRefusal refusalOfWay(const std::filesystem::path& folder) {
    std::error_code refused;
    static_cast<void>(std::filesystem::canonical(folder, refused));
    return {.number = static_cast<u32>(refused.value())};
}

bool hasReadableEntries(StoreCondition condition) {
    return condition == StoreCondition::None || condition == StoreCondition::Sound ||
           condition == StoreCondition::Damaged;
}

std::filesystem::path wholePath(const std::filesystem::path& path) {
    std::error_code failure;
    const std::filesystem::path whole = std::filesystem::absolute(path, failure);
    return failure ? path : whole;
}

std::filesystem::path partOf(std::filesystem::path target) {
    target += kPartSuffix;
    return target;
}

class CopiedSourceProxy final : public PackageSource {
public:
    CopiedSourceProxy(PackageSource& subject, WritableStoreFile& copy) noexcept
        : m_subject(subject), m_copy(copy) {}

    SourceByteCount fileBytes() override { return m_subject.fileBytes(); }

    SourceByteCount read(std::span<u8> window) override {
        const SourceByteCount given = m_subject.read(window);
        if (given.systemError.has_value() || given.bytes == 0) {
            return given;
        }
        m_written = m_copy.write(window.first(static_cast<usize>(given.bytes)));
        return m_written.isDone() ? given : SourceByteCount{.systemError = 0};
    }

    const FileChange& written() const noexcept { return m_written; }

private:
    PackageSource& m_subject;
    WritableStoreFile& m_copy;
    FileChange m_written;
};

class PartFileProxy {
public:
    PartFileProxy(StoreFileSystem& fileSystem, RefusalRetryStrategy retries,
                  std::filesystem::path name, std::unique_ptr<WritableStoreFile> file)
        : m_fileSystem(fileSystem), m_retries(retries), m_name(std::move(name)),
          m_file(std::move(file)), m_hold(m_file->hold()) {}

    ~PartFileProxy() {
        try {
            discard();
        } catch (const std::exception&) {
            log::write(log::Level::Warn, "The part file of an export is left beside its target.");
        }
    }
    GDL_NON_COPYABLE_NON_MOVABLE(PartFileProxy);

    WritableStoreFile& file() const noexcept { return *m_file; }

    std::optional<PackageExportRefusal> publishAs(const std::filesystem::path& target) {
        const FileChange flushed = m_file->flush();
        const FileChange closed = m_file->close();
        if (!flushed.isDone() || !closed.isDone()) {
            return unwritable(flushed.isDone() ? closed.refusal : flushed.refusal);
        }
        const FileChange moved = m_retries.run([&] {
            return m_hold->isStillAtItsName() ? m_fileSystem.moveToFreeName(m_name, target)
                                              : FileChange{.outcome = FileChangeOutcome::Refused,
                                                           .refusal = SystemRefusal{}};
        });
        if (!moved.isDone()) {
            return notMade(moved);
        }
        m_isPublished = true;
        return std::nullopt;
    }

private:
    void discard() {
        m_file.reset();
        if (!m_isPublished) {
            m_retries.run([&] {
                return m_hold->isStillAtItsName() ? m_fileSystem.remove(m_name) : FileChange{};
            });
        }
    }

    StoreFileSystem& m_fileSystem;
    RefusalRetryStrategy m_retries;
    std::filesystem::path m_name;
    std::unique_ptr<WritableStoreFile> m_file;
    std::unique_ptr<const HeldStoreLock> m_hold;
    bool m_isPublished = false;
};

} // namespace

PackageExportCommand::PackageExportCommand(StoreFileSystem& fileSystem, StoreClock& clock,
                                           std::filesystem::path installation,
                                           const VersionNumbers& game, RefusalPatience patience)
    : m_fileSystem(fileSystem), m_clock(clock), m_installation(std::move(installation)),
      m_game(game), m_patience(patience), m_retries(clock, patience) {}

Expected<ExportedPackage, PackageExportRefusal>
PackageExportCommand::execute(const PackageExportRequest& request) const {
    const Expected<StoreRoot, StoreRootRefusal> root =
        StoreRootRuleChain(m_fileSystem, m_installation).judge(request.store);
    if (!root) {
        return Unexpected(ofTheRoot(root.error()));
    }
    const Expected<StoreEntry, PackageExportRefusal> entry = findEntry(request);
    if (!entry) {
        return Unexpected(entry.error());
    }
    const std::filesystem::path target = wholePath(request.target);
    if (const Fault fault = judgeTarget(root->folder, target)) {
        return Unexpected(*fault);
    }
    if (const Fault fault =
            copyOut(StoreFolderFacade(m_fileSystem, root->folder), *entry, target)) {
        return Unexpected(*fault);
    }
    return ExportedPackage{.id = entry->id, .fileBytes = entry->fileBytes};
}

Expected<StoreEntry, PackageExportRefusal>
PackageExportCommand::findEntry(const PackageExportRequest& request) const {
    const Expected<StoreView, StoreRootRefusal> view =
        StoreConditionFacade(m_fileSystem, m_clock, m_installation, m_game, m_patience)
            .view(request.store);
    if (!view) {
        return Unexpected(ofTheRoot(view.error()));
    }
    if (!hasReadableEntries(view->condition)) {
        return Unexpected(ofTheCondition(*view));
    }
    const EntryPlace place =
        StoreEntryWordAdapter::fromPackageId(view->index.entries, request.package);
    if (place) {
        return view->index.entries.at(*place);
    }
    return Unexpected(view->condition == StoreCondition::Damaged
                          ? ofTheCondition(*view)
                          : unknown(request.package, place.error()));
}

PackageExportCommand::Fault
PackageExportCommand::judgeTarget(const std::filesystem::path& root,
                                  const std::filesystem::path& target) const {
    if (const std::optional<AddonCode> tooLong = StorePathRuleChain::exportTargetFault(target)) {
        return ofTheTarget({.code = *tooLong});
    }
    const FolderAncestry place = visitKeptFolders(root, target);
    if (place == FolderAncestry::Inside) {
        return ofTheTarget({.code = AddonCode::StoreTargetInside});
    }
    const FileLook found = m_fileSystem.look(target);
    switch (found.presence) {
    case FilePresence::Absent:
    case FilePresence::FolderAbsent:
        return place == FolderAncestry::Outside
                   ? std::nullopt
                   : Fault(unwritable(refusalOfWay(target.parent_path())));
    case FilePresence::Unreadable: return unwritable(found.refusal);
    default: return nameIsTaken();
    }
}

FolderAncestry PackageExportCommand::visitKeptFolders(const std::filesystem::path& root,
                                                      const std::filesystem::path& target) const {
    const FolderAncestryVisitor store(root);
    const StoreRootRuleChain installation(m_fileSystem, m_installation);
    const std::filesystem::path folder = target.parent_path();
    const std::array found{store.visit(target), store.visit(folder),
                           installation.visitLauncherState(target),
                           installation.visitLauncherState(folder)};
    if (std::ranges::contains(found, FolderAncestry::Inside)) {
        return FolderAncestry::Inside;
    }
    if (!std::ranges::contains(found, FolderAncestry::CannotTell)) {
        return FolderAncestry::Outside;
    }
    const bool areKeptFoldersKnown =
        store.visit(root) == FolderAncestry::Inside &&
        installation.visitLauncherState(m_installation / kLauncherStateName) !=
            FolderAncestry::CannotTell;
    return areKeptFoldersKnown ? FolderAncestry::CannotTell : FolderAncestry::Inside;
}

PackageExportCommand::Fault
PackageExportCommand::clearPartName(const ReadableStoreFile& stored,
                                    const std::filesystem::path& part) const {
    const FileLook found = m_fileSystem.look(part);
    switch (found.presence) {
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return std::nullopt;
    case FilePresence::Unreadable: return unwritable(found.refusal);
    case FilePresence::File: break;
    default: return nameIsTaken();
    }
    if (Fault fault = judgeLeftover(stored, part)) {
        return fault;
    }
    const FileChange removed = m_retries.run([&] { return m_fileSystem.remove(part); });
    return removed.outcome == FileChangeOutcome::Refused ? Fault(unwritable(removed.refusal))
                                                         : std::nullopt;
}

PackageExportCommand::Fault
PackageExportCommand::judgeLeftover(const ReadableStoreFile& stored,
                                    const std::filesystem::path& part) const {
    if (!m_retries.run([&] { return changeOfUse(m_fileSystem.probeLock(part)); }).isDone()) {
        return nameIsTaken();
    }
    const StoreFileOpening opening = m_retries.run([&] { return m_fileSystem.open(part); });
    if (opening.file == nullptr) {
        return opening.found.refusal ? unwritable(opening.found.refusal) : nameIsTaken();
    }
    const u64 partBytes = opening.file->length();
    if (partBytes == 0) {
        return std::nullopt;
    }
    if (partBytes > stored.length()) {
        return nameIsTaken();
    }
    std::vector<u8> left(std::min(partBytes, u64{StoreLimits::kMostComparedPartBytes}));
    std::vector<u8> wanted(left.size());
    const FileReading ofPart = m_retries.run([&] { return opening.file->readAt(0, left); });
    if (ofPart.outcome == FileReadOutcome::Refused) {
        return unwritable(ofPart.refusal);
    }
    const FileReading ofStored = m_retries.run([&] { return stored.readAt(0, wanted); });
    if (ofStored.outcome == FileReadOutcome::Refused) {
        return ofTheStore(withNumber(AddonCode::PackageUnreadable, ofStored.refusal));
    }
    const bool isLeftover = ofPart.bytes == left.size() && ofStored.bytes == wanted.size() &&
                            std::ranges::equal(left, wanted);
    return isLeftover ? std::nullopt : Fault(nameIsTaken());
}

PackageExportCommand::Fault
PackageExportCommand::copyOut(const StoreFolderFacade& folder, const StoreEntry& entry,
                              const std::filesystem::path& target) const {
    StoredPackageOpening stored = StoredPackageRuleChain::openInPlace(folder, entry, m_retries);
    if (stored.refusal.has_value()) {
        return ofTheStore(*std::move(stored.refusal));
    }
    const std::filesystem::path part = partOf(target);
    if (Fault fault = clearPartName(*stored.file, part)) {
        return fault;
    }
    StoreFileCreation created = m_retries.run([&] { return m_fileSystem.create(part); });
    if (created.file == nullptr) {
        return notMade(created.change);
    }
    PartFileProxy copy(m_fileSystem, m_retries, part, std::move(created.file));
    StoredPackageSourceAdapter source(*stored.file, m_retries);
    CopiedSourceProxy copying(source, copy.file());
    PackageIdentity identity;
    std::optional<PackageRefusal> refusal =
        PackageWindowIterator(copying, StoreLimits::kMostPackageBytes, entry.id)
            .conclude(std::nullopt, identity);
    if (!copying.written().isDone()) {
        return unwritable(copying.written().refusal);
    }
    if (refusal.has_value()) {
        return ofTheStore(StoredPackageRuleChain::inWordsOfTheStore(*std::move(refusal)));
    }
    if (Fault fault = copy.publishAs(target)) {
        return fault;
    }
    if (const FileChange flushed = m_fileSystem.flushFolder(target.parent_path());
        !flushed.isDone()) {
        log::warn("The add-on is written, but its folder could not be flushed to the device ({}).",
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
    return std::nullopt;
}

} // namespace gdl
