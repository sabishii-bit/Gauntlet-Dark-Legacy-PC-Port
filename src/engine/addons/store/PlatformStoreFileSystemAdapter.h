#pragma once

#include <filesystem>
#include <optional>

#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

class PlatformStoreFileSystemAdapter final : public StoreFileSystem {
public:
    FileLook look(const std::filesystem::path& path) override;
    FolderLook list(const std::filesystem::path& folder) override;
    FileChange makeFolder(const std::filesystem::path& path) override;
    StoreFileCreation create(const std::filesystem::path& path) override;
    StoreFileOpening open(const std::filesystem::path& path) override;
    FileChange replace(const std::filesystem::path& from, const std::filesystem::path& to) override;
    FileChange moveToFreeName(const std::filesystem::path& from,
                              const std::filesystem::path& to) override;
    FileChange remove(const std::filesystem::path& path) override;
    FileChange flushFolder(const std::filesystem::path& folder) override;
    std::optional<u64> freeBytes(const std::filesystem::path& folder) override;
    StoreLockAttempt tryLock(const std::filesystem::path& path) override;
    FileLockProbe probeLock(const std::filesystem::path& path) override;
    StoreRandomBytes drawRandomBytes() override;
};

} // namespace gdl
