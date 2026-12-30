#pragma once

#include <filesystem>
#include <optional>
#include <variant>

#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

enum class IndexFile : u8 { Current, Pending, Earlier, PendingEarlier, Damaged };

enum class PackageFolder : u8 { Packages, Received };

struct PackagePlace {
    PackageFolder folder = PackageFolder::Received;
    StoredPackageName name;

    bool operator==(const PackagePlace&) const = default;
};

using StoreFilePlace = std::variant<IndexFile, PackagePlace, ArrivalName>;

class StoreFolderFacade {
public:
    StoreFolderFacade(StoreFileSystem& fileSystem, std::filesystem::path root);

    const std::filesystem::path& root() const noexcept { return m_root; }

    FileLook lookAtRoot() const;
    FileLook look(StoreFolder folder) const;
    FileLook look(const StoreFilePlace& file) const;
    FolderLook listRoot() const;
    FolderLook list(StoreFolder folder) const;

    FileChange makeRoot() const;
    FileChange makeFolder(StoreFolder folder) const;
    FileChange flushFolderAroundRoot() const;
    FileChange flushRoot() const;
    FileChange flushFolder(StoreFolder folder) const;

    StoreFileCreation create(const StoreFilePlace& file) const;
    StoreFileOpening open(const StoreFilePlace& file) const;
    FileChange replace(const StoreFilePlace& from, const StoreFilePlace& to) const;
    FileChange moveToFreeName(const StoreFilePlace& from, const StoreFilePlace& to) const;
    FileChange remove(const StoreFilePlace& file) const;

    StoreLockAttempt tryLock() const;
    FileLockProbe probeLock() const;
    std::optional<u64> freeBytes() const;
    ArrivalName drawArrivalName() const;

private:
    std::filesystem::path pathOf(StoreFolder folder) const;
    std::filesystem::path pathOf(StoreRootFile file) const;
    std::filesystem::path pathOf(const StoreFilePlace& file) const;

    StoreFileSystem& m_fileSystem;
    std::filesystem::path m_root;
};

} // namespace gdl
