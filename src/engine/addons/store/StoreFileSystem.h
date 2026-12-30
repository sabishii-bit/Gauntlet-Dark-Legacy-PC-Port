#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

using StoreRandomBytes = std::array<u8, 8>;

class HeldStoreLock {
public:
    HeldStoreLock() = default;
    virtual ~HeldStoreLock() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(HeldStoreLock);

    virtual bool isStillAtItsName() const = 0;
};

class WritableStoreFile {
public:
    WritableStoreFile() = default;
    virtual ~WritableStoreFile() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(WritableStoreFile);

    virtual FileChange write(std::span<const u8> bytes) = 0;
    virtual FileChange flush() = 0;
    virtual FileChange close() = 0;
    virtual std::unique_ptr<const HeldStoreLock> hold() const = 0;
};

class ReadableStoreFile {
public:
    ReadableStoreFile() = default;
    virtual ~ReadableStoreFile() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(ReadableStoreFile);

    virtual u64 length() const = 0;
    virtual FileReading readAt(u64 offset, std::span<u8> window) const = 0;
};

struct StoreFileCreation {
    FileChange change;
    std::unique_ptr<WritableStoreFile> file = nullptr;
};

struct StoreFileOpening {
    FileLook found;
    std::unique_ptr<const ReadableStoreFile> file = nullptr;
};

struct StoreLockAttempt {
    FileLockOutcome outcome = FileLockOutcome::CannotOpen;
    std::optional<SystemRefusal> refusal = std::nullopt;
    std::unique_ptr<const HeldStoreLock> lock = nullptr;
};

class StoreFileSystem {
public:
    StoreFileSystem() = default;
    virtual ~StoreFileSystem() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(StoreFileSystem);

    virtual FileLook look(const std::filesystem::path& path) = 0;
    virtual FolderLook list(const std::filesystem::path& folder) = 0;
    virtual FileChange makeFolder(const std::filesystem::path& path) = 0;
    virtual StoreFileCreation create(const std::filesystem::path& path) = 0;
    virtual StoreFileOpening open(const std::filesystem::path& path) = 0;
    virtual FileChange replace(const std::filesystem::path& from,
                               const std::filesystem::path& to) = 0;
    virtual FileChange moveToFreeName(const std::filesystem::path& from,
                                      const std::filesystem::path& to) = 0;
    virtual FileChange remove(const std::filesystem::path& path) = 0;
    virtual FileChange flushFolder(const std::filesystem::path& folder) = 0;
    virtual std::optional<u64> freeBytes(const std::filesystem::path& folder) = 0;
    virtual StoreLockAttempt tryLock(const std::filesystem::path& path) = 0;
    virtual FileLockProbe probeLock(const std::filesystem::path& path) = 0;
    virtual StoreRandomBytes drawRandomBytes() = 0;
};

} // namespace gdl
