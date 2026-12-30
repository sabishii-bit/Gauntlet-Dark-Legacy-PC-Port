#include "engine/addons/store/StagedArrivalAdapter.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/IncomingFolderAdapter.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Expected.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/io/ByteWriter.h"
#include "engine/io/Sha256.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/FolderAncestryVisitor.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

constexpr std::string_view kIdentityTag = "gdl-addon-v1";

#ifdef _WIN32
constexpr SystemRefusal kFileAbsent{.number = 2};
constexpr SystemRefusal kFolderAbsent{.number = 3};
#else
constexpr SystemRefusal kFileAbsent{.number = ENOENT};
constexpr SystemRefusal kFolderAbsent{.number = ENOENT};
#endif

class ArrivalIdentityBuilder {
public:
    explicit ArrivalIdentityBuilder(u64 packageBytes) {
        std::vector<u8> head;
        ByteWriter writer(head);
        writer.writeString(kIdentityTag);
        writer.writeU64(packageBytes);
        m_digest.update(head);
    }

    void takeChunk(std::span<const u8> chunk) {
        Sha256 digest;
        digest.update(chunk);
        m_digest.update(digest.finish());
    }

    PackageId build() const { return {.bytes = m_digest.finish()}; }

private:
    Sha256 m_digest;
};

PackageRefusal unreadable(const std::optional<SystemRefusal>& refusal) {
    return {.code = AddonCode::FileUnreadable,
            .values = {RefusalValue::ofInteger(refusal.value_or(SystemRefusal{}).number)}};
}

PackageRefusal unwritable(const FileChange& change) {
    PackageRefusal refusal{.code = AddonCode::StoreUnwritable};
    if (change.refusal.has_value()) {
        refusal.values.front() = RefusalValue::ofInteger(change.refusal->number);
    }
    return refusal;
}

PackageRefusal changed(u64 expected, u64 found) {
    return {.code = AddonCode::FileChanged,
            .values = {RefusalValue::ofInteger(expected), RefusalValue::ofInteger(found)}};
}

PackageRefusal faultOfSource(const FileLook& found) {
    switch (found.presence) {
    case FilePresence::NotLocal: return {.code = AddonCode::PackageNotLocal};
    case FilePresence::Absent: return unreadable(kFileAbsent);
    case FilePresence::FolderAbsent: return unreadable(kFolderAbsent);
    default: return unreadable(found.refusal);
    }
}

} // namespace

StagedArrivalAdapter::StagedArrivalAdapter(StoreFileSystem& fileSystem,
                                           const std::filesystem::path& root,
                                           RefusalRetryStrategy retries)
    : m_fileSystem(fileSystem), m_folder(fileSystem, root), m_retries(retries) {}

StagedArrivalAdapter::~StagedArrivalAdapter() {
    try {
        discard();
    } catch (const std::exception&) {
        log::write(log::Level::Warn, "An arriving add-on is left until the store is next opened.");
    }
}

Expected<ArrivalSource, PackageRefusal>
StagedArrivalAdapter::openSource(const std::filesystem::path& path) const {
    StoreFileOpening opening{.found = m_fileSystem.look(path)};
    if (opening.found.presence == FilePresence::File) {
        opening = m_retries.run([&] { return m_fileSystem.open(path); });
    }
    if (opening.file == nullptr) {
        return Unexpected(faultOfSource(opening.found));
    }
    const u64 fileBytes = opening.file->length();
    if (fileBytes > StoreLimits::kMostPackageBytes) {
        return Unexpected(
            PackageRefusal{.code = AddonCode::FileTooLarge,
                           .values = {RefusalValue::ofInteger(fileBytes),
                                      RefusalValue::ofInteger(StoreLimits::kMostPackageBytes)}});
    }
    if (liesInTheStore(path)) {
        return Unexpected(PackageRefusal{.code = AddonCode::StoreSourceInside});
    }
    return ArrivalSource{.path = path, .file = std::move(opening.file)};
}

std::optional<PackageRefusal> StagedArrivalAdapter::stage(const ArrivalSource& source) {
    discard();
    const ArrivalFileCreation arrival = IncomingFolderAdapter(m_folder, m_retries).create();
    if (arrival.file == nullptr) {
        return unwritable(arrival.change);
    }
    m_staged = StagedArrival{.name = arrival.name, .fileBytes = source.file->length(), .id = {}};
    std::optional<PackageRefusal> refusal = copyWhole(source, *arrival.file);
    if (const FileChange closed = arrival.file->close(); !refusal && !closed.isDone()) {
        refusal = unwritable(closed);
    }
    if (refusal) {
        discard();
    }
    return refusal;
}

bool StagedArrivalAdapter::liesInTheStore(const std::filesystem::path& path) const {
    const FilePresence root = m_folder.lookAtRoot().presence;
    if (root == FilePresence::Absent || root == FilePresence::FolderAbsent) {
        return false;
    }
    return FolderAncestryVisitor(m_folder.root()).visit(path) != FolderAncestry::Outside;
}

std::optional<PackageRefusal> StagedArrivalAdapter::copyWhole(const ArrivalSource& source,
                                                              WritableStoreFile& copy) {
    const u64 fileBytes = source.file->length();
    ArrivalIdentityBuilder identity(fileBytes);
    std::vector<u8> buffer(PackageLimits::kChunkBytes);
    for (u64 place = 0; place < fileBytes; place += buffer.size()) {
        buffer.resize(std::min(u64{PackageLimits::kChunkBytes}, fileBytes - place));
        const FileReading reading =
            m_retries.run([&] { return source.file->readAt(place, buffer); });
        if (reading.outcome == FileReadOutcome::Refused) {
            return unreadable(reading.refusal);
        }
        if (reading.bytes != buffer.size()) {
            return changed(fileBytes, place + reading.bytes);
        }
        identity.takeChunk(buffer);
        if (const FileChange written = copy.write(buffer); !written.isDone()) {
            return unwritable(written);
        }
    }
    if (std::optional<PackageRefusal> refusal = judgeLengthAgain(source)) {
        return refusal;
    }
    if (const FileChange flushed = copy.flush(); !flushed.isDone()) {
        return unwritable(flushed);
    }
    m_staged->id = identity.build();
    return std::nullopt;
}

std::optional<PackageRefusal>
StagedArrivalAdapter::judgeLengthAgain(const ArrivalSource& source) const {
    const StoreFileOpening opening = m_fileSystem.open(source.path);
    if (opening.file == nullptr || opening.file->length() == source.file->length()) {
        return std::nullopt;
    }
    return changed(source.file->length(), opening.file->length());
}

void StagedArrivalAdapter::discard() {
    if (m_staged.has_value()) {
        m_retries.run([&] { return m_folder.remove(m_staged->name); });
        m_staged.reset();
    }
}

} // namespace gdl
