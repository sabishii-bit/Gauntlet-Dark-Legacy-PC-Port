#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"

#include <array>
#include <bit>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <utility>

#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/platform/DurableFileAdapter.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"

namespace gdl {

namespace {

class HeldLockAdapter final : public HeldStoreLock {
public:
    HeldLockAdapter(HeldFileLock lock, std::filesystem::path path)
        : m_lock(std::move(lock)), m_path(std::move(path)) {}

    bool isStillAtItsName() const override { return m_lock.stillAt(m_path); }

private:
    HeldFileLock m_lock;
    std::filesystem::path m_path;
};

class WritableFileAdapter final : public WritableStoreFile {
public:
    WritableFileAdapter(DurableFileAdapter file, std::filesystem::path path)
        : m_file(std::move(file)), m_path(std::move(path)) {}

    FileChange write(std::span<const u8> bytes) override { return m_file.write(bytes); }
    FileChange flush() override { return m_file.flush(); }
    FileChange close() override { return m_file.close(); }
    std::unique_ptr<const HeldStoreLock> hold() const override {
        return std::make_unique<HeldLockAdapter>(m_file.holdAt(m_path), m_path);
    }

private:
    DurableFileAdapter m_file;
    std::filesystem::path m_path;
};

class ReadableFileAdapter final : public ReadableStoreFile {
public:
    explicit ReadableFileAdapter(SharedFileReadAdapter file) noexcept : m_file(std::move(file)) {}

    u64 length() const override { return m_file.length(); }
    FileReading readAt(u64 offset, std::span<u8> window) const override {
        return m_file.readAt(offset, window);
    }

private:
    SharedFileReadAdapter m_file;
};

} // namespace

FileLook PlatformStoreFileSystemAdapter::look(const std::filesystem::path& path) {
    return FilePresenceAdapter::look(path);
}

FolderLook PlatformStoreFileSystemAdapter::list(const std::filesystem::path& folder) {
    return FilePresenceAdapter::list(folder);
}

FileChange PlatformStoreFileSystemAdapter::makeFolder(const std::filesystem::path& path) {
    return FileMoveAdapter::makeFolder(path);
}

StoreFileCreation PlatformStoreFileSystemAdapter::create(const std::filesystem::path& path) {
    DurableFileCreation created = DurableFileAdapter::create(path);
    if (!created.file.has_value()) {
        return {.change = created.change};
    }
    return {.change = created.change,
            .file = std::make_unique<WritableFileAdapter>(*std::move(created.file), path)};
}

StoreFileOpening PlatformStoreFileSystemAdapter::open(const std::filesystem::path& path) {
    SharedFileOpening opened = SharedFileReadAdapter::open(path);
    if (!opened.file.has_value()) {
        return {.found = opened.found};
    }
    return {.found = opened.found,
            .file = std::make_unique<ReadableFileAdapter>(*std::move(opened.file))};
}

FileChange PlatformStoreFileSystemAdapter::replace(const std::filesystem::path& from,
                                                   const std::filesystem::path& to) {
    return FileMoveAdapter::replace(from, to);
}

FileChange PlatformStoreFileSystemAdapter::moveToFreeName(const std::filesystem::path& from,
                                                          const std::filesystem::path& to) {
    return FileMoveAdapter::moveToFreeName(from, to);
}

FileChange PlatformStoreFileSystemAdapter::remove(const std::filesystem::path& path) {
    return FileMoveAdapter::remove(path);
}

FileChange PlatformStoreFileSystemAdapter::flushFolder(const std::filesystem::path& folder) {
    return FileMoveAdapter::flushFolder(folder);
}

std::optional<u64> PlatformStoreFileSystemAdapter::freeBytes(const std::filesystem::path& folder) {
    return FileMoveAdapter::freeBytes(folder);
}

StoreLockAttempt PlatformStoreFileSystemAdapter::tryLock(const std::filesystem::path& path) {
    FileLockAttempt attempt = FileLockAdapter::tryLock(path);
    if (!attempt.lock.has_value()) {
        return {.outcome = attempt.outcome, .refusal = attempt.refusal};
    }
    return {.outcome = attempt.outcome,
            .refusal = attempt.refusal,
            .lock = std::make_unique<HeldLockAdapter>(*std::move(attempt.lock), path)};
}

FileLockProbe PlatformStoreFileSystemAdapter::probeLock(const std::filesystem::path& path) {
    return FileLockAdapter::probe(path);
}

StoreRandomBytes PlatformStoreFileSystemAdapter::drawRandomBytes() {
    std::random_device source;
    return std::bit_cast<StoreRandomBytes>(std::array<u32, 2>{source(), source()});
}

} // namespace gdl
