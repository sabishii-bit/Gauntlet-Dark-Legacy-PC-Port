#include "engine/addons/store/IndexLoadChain.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/IndexShapeVisitor.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Log.h"
#include "engine/core/Strings.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

constexpr FileLook kNothing{.presence = FilePresence::Absent, .length = 0, .refusal = std::nullopt};

bool isGone(const FileLook& look) {
    return look.presence == FilePresence::Absent || look.presence == FilePresence::FolderAbsent;
}

FileLook lookIn(const FolderLook& root, StoreRootFile file) {
    const std::filesystem::path wanted(StoredNameAdapter::textOf(file));
    const auto listed = std::ranges::find(root.names, wanted, &ListedName::name);
    return listed == root.names.end() ? kNothing : listed->look;
}

IndexStanding standingOf(IndexVerdict verdict) {
    switch (verdict) {
    case IndexVerdict::Sound: return IndexStanding::Sound;
    case IndexVerdict::Damaged: return IndexStanding::Damaged;
    case IndexVerdict::Newer: return IndexStanding::Newer;
    case IndexVerdict::Unreadable: break;
    }
    return IndexStanding::Unreadable;
}

PendingIndex leftoverIn(const FolderLook& root) {
    const FileLook look = lookIn(root, StoreRootFile::PendingIndex);
    switch (look.presence) {
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return PendingIndex::None;
    case FilePresence::File:
    case FilePresence::Link:
    case FilePresence::NotLocal: return PendingIndex::Stale;
    case FilePresence::Folder:
    case FilePresence::Other:
    case FilePresence::Unreadable: break;
    }
    return PendingIndex::LeftAlone;
}

bool mayBeHalfWritten(const IndexLoading& loading) {
    return loading.standing == IndexStanding::Damaged &&
           (loading.reading.damage == IndexDamage::Json || loading.text.empty());
}

bool mayHoldPackages(const PackageFolderListing& folder) {
    return (!folder.isComplete() && !folder.isLost()) ||
           std::ranges::any_of(folder.packages, [](const StoredFile& file) {
               return StoreFolderIterator::isFileOrLink(file.look) ||
                      file.look.presence == FilePresence::Unreadable;
           });
}

} // namespace

std::optional<AddonCode> IndexLoading::code() const noexcept {
    switch (standing) {
    case IndexStanding::Newer: return AddonCode::StoreNewer;
    case IndexStanding::Unreadable: return AddonCode::StoreIndexUnreadable;
    case IndexStanding::NotLocal: return AddonCode::StoreIndexNotLocal;
    case IndexStanding::NameTaken: return AddonCode::StoreNameTaken;
    case IndexStanding::Sound:
    case IndexStanding::Empty:
    case IndexStanding::Lost:
    case IndexStanding::Damaged: break;
    }
    return std::nullopt;
}

IndexLoadChain::IndexLoadChain(const StoreFolderFacade& folder, StoreClock& clock,
                               const VersionNumbers& game, RefusalPatience patience) noexcept
    : m_folder(folder), m_clock(clock), m_retries(clock, patience), m_game(game) {}

IndexLoading IndexLoadChain::load() const {
    IndexLoading loading = loadOnce();
    for (u32 reread = 0; reread < StoreLimits::kIndexRereads && mayBeHalfWritten(loading);
         ++reread) {
        if (m_clock.wait(StoreLimits::kIndexRereadPause) == StoreWait::Stopped) {
            return {};
        }
        loading = loadOnce();
    }
    return loading;
}

FileChange IndexLoadChain::putPendingInPlace() const {
    const FileChange named = m_retries.run(
        [&] { return m_folder.moveToFreeName(IndexFile::Pending, IndexFile::Current); });
    if (!named.isDone()) {
        return named;
    }
    if (const FileChange flushed = m_folder.flushRoot(); !flushed.isDone()) {
        log::warn("The list of add-ons has its name, but its folder could not be flushed to the "
                  "device ({}).",
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
    return named;
}

IndexLoading IndexLoadChain::loadOnce() const {
    const FolderLook root = m_folder.listRoot();
    if (!root.isComplete() && !isGone(root.folder)) {
        return loadingOf({.found = root.folder, .text = {}, .reading = {}});
    }
    NamedFile index = read(IndexFile::Current, lookIn(root, StoreRootFile::Index));
    if (isGone(index.found)) {
        return loadWithoutIndex(root);
    }
    IndexLoading loading = loadingOf(std::move(index));
    if (loading.standing == IndexStanding::Sound || loading.standing == IndexStanding::Damaged) {
        loading.pending = leftoverIn(root);
    }
    return loading;
}

IndexLoading IndexLoadChain::loadWithoutIndex(const FolderLook& root) const {
    IndexLoading loading;
    if (isNameTaken(root)) {
        loading.standing = IndexStanding::NameTaken;
        return loading;
    }
    NamedFile pending = read(IndexFile::Pending, lookIn(root, StoreRootFile::PendingIndex));
    const FilePresence presence = pending.found.presence;
    const bool isBroken = pending.reading.verdict == IndexVerdict::Damaged;
    if (presence == FilePresence::Unreadable || (presence == FilePresence::File && !isBroken)) {
        loading = loadingOf(std::move(pending));
        if (loading.standing == IndexStanding::Sound) {
            loading.pending = PendingIndex::IsTheIndex;
        }
        return loading;
    }
    loading.pending = leftoverIn(root);
    if (holdsPackages()) {
        loading.standing = IndexStanding::Lost;
        return loading;
    }
    loading.standing = IndexStanding::Empty;
    loading.reading.verdict = IndexVerdict::Sound;
    return loading;
}

IndexLoadChain::NamedFile IndexLoadChain::read(IndexFile file, const FileLook& listed) const {
    NamedFile named{.found = listed, .text = {}, .reading = {}};
    if (listed.presence == FilePresence::File) {
        named.reading = StoreIndexReadBuilder::readWithinMemory([&]() -> IndexReading {
            named = m_retries.run([&] { return readWhole(file); });
            return named.found.presence == FilePresence::File
                       ? StoreIndexReadBuilder::build(named.text, m_game, m_clock.today())
                       : IndexReading{};
        });
    }
    return named;
}

IndexLoadChain::NamedFile IndexLoadChain::readWhole(IndexFile file) const {
    const StoreFileOpening opening = m_folder.open(file);
    NamedFile named{.found = opening.found, .text = {}, .reading = {}};
    if (opening.file == nullptr) {
        return named;
    }
    std::vector<u8> bytes(static_cast<usize>(
        std::min(opening.file->length(), u64{StoreLimits::kMostIndexBytes} + 1)));
    const FileReading reading = opening.file->readAt(0, bytes);
    if (reading.outcome == FileReadOutcome::Refused) {
        named.found = {
            .presence = FilePresence::Unreadable, .length = 0, .refusal = reading.refusal};
        return named;
    }
    bytes.resize(reading.bytes);
    named.text.assign(bytes.begin(), bytes.end());
    return named;
}

bool IndexLoadChain::isNameTaken(const FolderLook& root) const {
    const std::string_view wanted = StoredNameAdapter::textOf(StoreRootFile::Index);
    const bool standsInAnotherCase = std::ranges::any_of(root.names, [&](const ListedName& listed) {
        const std::string name = FileNameTextAdapter::utf8Of(listed.name);
        return name != wanted && toLowerAscii(name) == wanted;
    });
    return standsInAnotherCase && !isGone(m_folder.look(IndexFile::Current));
}

bool IndexLoadChain::holdsPackages() const {
    const StoreFolderListing folders = StoreFolderIterator::list(m_folder);
    return mayHoldPackages(folders.packages) || mayHoldPackages(folders.received);
}

IndexLoading IndexLoadChain::loadingOf(NamedFile file) {
    IndexLoading loading;
    loading.refusal = file.found.refusal;
    switch (file.found.presence) {
    case FilePresence::File: loading.standing = standingOf(file.reading.verdict); break;
    case FilePresence::NotLocal: loading.standing = IndexStanding::NotLocal; break;
    default: break;
    }
    loading.reading = std::move(file.reading);
    loading.text = std::move(file.text);
    return loading;
}

} // namespace gdl
