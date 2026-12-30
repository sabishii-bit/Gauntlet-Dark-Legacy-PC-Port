#pragma once

#include <filesystem>
#include <optional>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class FileLockOutcome : u8 { Taken, Held, Moved, Link, NotAFile, CannotOpen, CannotLock };

class HeldFileLock {
public:
#ifdef _WIN32
    using NativeFile = void*;
#else
    using NativeFile = int;
#endif

    explicit HeldFileLock(NativeFile locked) noexcept;
    HeldFileLock(HeldFileLock&& other) noexcept;
    HeldFileLock& operator=(HeldFileLock&& other) noexcept;
    ~HeldFileLock();
    GDL_NON_COPYABLE(HeldFileLock);

    bool stillAt(const std::filesystem::path& path) const;

private:
    void letGo() noexcept;

    NativeFile m_file;
};

struct FileLockAttempt {
    FileLockOutcome outcome = FileLockOutcome::CannotOpen;
    std::optional<SystemRefusal> refusal;
    std::optional<HeldFileLock> lock;
};

struct FileLockProbe {
    bool present = false;
    bool held = false;
    bool writable = true;

    bool operator==(const FileLockProbe&) const = default;
};

class FileLockAdapter {
public:
    static FileLockAttempt tryLock(const std::filesystem::path& path);
    static FileLockAttempt secondLook(HeldFileLock lock, const std::filesystem::path& path);
    static FileLockProbe probe(const std::filesystem::path& path);

    static FileLockOutcome outcomeOfOpening(FilePresence presence, SystemRefusal refusal) noexcept;
    static FileLockOutcome outcomeOfLocking(SystemRefusal refusal) noexcept;
};

} // namespace gdl
