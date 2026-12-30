#include "engine/platform/FileLockAdapter.h"

#include <utility>

#ifdef _WIN32
#include <algorithm>

#include <windows.h> // IWYU pragma: keep
#else
#include <cerrno>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gdl {

namespace {

using NativeFile = HeldFileLock::NativeFile;

enum class LockFileOpening : u8 { MadeWhenAbsent, ToWrite, ToRead };
enum class LockSharing : u8 { Exclusive, Shared };

bool isLockable(FilePresence presence) {
    return presence == FilePresence::File || presence == FilePresence::NotLocal;
}

bool isMissing(FilePresence presence) {
    return presence == FilePresence::Absent || presence == FilePresence::FolderAbsent;
}

FileLockAttempt unlocked(FileLockOutcome outcome, std::optional<SystemRefusal> refusal) {
    return {.outcome = outcome, .refusal = refusal, .lock = std::nullopt};
}

#ifdef _WIN32

constexpr NativeFile kNoFile = nullptr;
constexpr DWORD kLockedBytes = 1;

SystemRefusal lastRefusal() {
    return {.number = GetLastError()};
}

NativeFile opened(const std::filesystem::path& path, DWORD access, DWORD sharing, DWORD making,
                  DWORD flags) {
    HANDLE file = CreateFileW(path.c_str(), access, sharing, nullptr, making, flags, nullptr);
    return file == INVALID_HANDLE_VALUE ? kNoFile : file;
}

NativeFile openLockFile(const std::filesystem::path& path, LockFileOpening opening) {
    const DWORD access =
        opening == LockFileOpening::ToRead ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE;
    const DWORD making = opening == LockFileOpening::MadeWhenAbsent ? OPEN_ALWAYS : OPEN_EXISTING;
    return opened(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, making,
                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT);
}

NativeFile openNamedEntry(const std::filesystem::path& path) {
    return opened(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_EXISTING,
                  FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
}

void closeFile(NativeFile file) noexcept {
    CloseHandle(file);
}

bool lockAtOnce(NativeFile file, LockSharing sharing) {
    const DWORD exclusive = sharing == LockSharing::Exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0;
    OVERLAPPED place{};
    return LockFileEx(file, exclusive | LOCKFILE_FAIL_IMMEDIATELY, 0, kLockedBytes, 0, &place) !=
           FALSE;
}

void unlock(NativeFile file) noexcept {
    OVERLAPPED place{};
    UnlockFileEx(file, 0, kLockedBytes, 0, &place);
}

FileLook lookOf(NativeFile file) {
    BY_HANDLE_FILE_INFORMATION facts{};
    if (GetFileInformationByHandle(file, &facts) == FALSE) {
        return {.presence = FilePresence::Unreadable, .length = 0, .refusal = lastRefusal()};
    }
    FILE_ATTRIBUTE_TAG_INFO mark{};
    if ((facts.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
        GetFileInformationByHandleEx(file, FileAttributeTagInfo, &mark, sizeof(mark)) == FALSE) {
        return {.presence = FilePresence::Unreadable, .length = 0, .refusal = lastRefusal()};
    }
    return {.presence =
                FilePresenceAdapter::presenceOfMarks(facts.dwFileAttributes, mark.ReparseTag),
            .length = 0,
            .refusal = std::nullopt};
}

bool isSameById(const FILE_ID_INFO& left, const FILE_ID_INFO& right) {
    return left.VolumeSerialNumber == right.VolumeSerialNumber &&
           std::ranges::equal(left.FileId.Identifier, right.FileId.Identifier);
}

bool isSameByIndex(const BY_HANDLE_FILE_INFORMATION& left,
                   const BY_HANDLE_FILE_INFORMATION& right) {
    return left.dwVolumeSerialNumber == right.dwVolumeSerialNumber &&
           left.nFileIndexHigh == right.nFileIndexHigh && left.nFileIndexLow == right.nFileIndexLow;
}

bool isSameFile(NativeFile left, NativeFile right) {
    FILE_ID_INFO leftId{};
    FILE_ID_INFO rightId{};
    if (GetFileInformationByHandleEx(left, FileIdInfo, &leftId, sizeof(leftId)) != FALSE &&
        GetFileInformationByHandleEx(right, FileIdInfo, &rightId, sizeof(rightId)) != FALSE) {
        return isSameById(leftId, rightId);
    }
    BY_HANDLE_FILE_INFORMATION leftFacts{};
    BY_HANDLE_FILE_INFORMATION rightFacts{};
    return GetFileInformationByHandle(left, &leftFacts) != FALSE &&
           GetFileInformationByHandle(right, &rightFacts) != FALSE &&
           isSameByIndex(leftFacts, rightFacts);
}

#else

constexpr NativeFile kNoFile = -1;
constexpr mode_t kLockFileMode = 0666;

SystemRefusal lastRefusal() {
    return {.number = static_cast<u32>(errno)};
}

int flagsOf(LockFileOpening opening) {
    switch (opening) {
    case LockFileOpening::MadeWhenAbsent: return O_RDWR | O_CREAT;
    case LockFileOpening::ToWrite: return O_RDWR;
    case LockFileOpening::ToRead: return O_RDONLY | O_NONBLOCK;
    }
    return O_RDONLY;
}

NativeFile openLockFile(const std::filesystem::path& path, LockFileOpening opening) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    return ::open(path.c_str(), flagsOf(opening) | O_CLOEXEC | O_NOFOLLOW, kLockFileMode);
}

void closeFile(NativeFile file) noexcept {
    ::close(file);
}

bool lockAtOnce(NativeFile file, LockSharing sharing) {
    const int kind = sharing == LockSharing::Exclusive ? LOCK_EX : LOCK_SH;
    return flock(file, kind | LOCK_NB) == 0;
}

void unlock(NativeFile file) noexcept {
    flock(file, LOCK_UN);
}

FileLook lookOf(NativeFile file) {
    struct stat status {};
    if (fstat(file, &status) != 0) {
        return {.presence = FilePresence::Unreadable, .length = 0, .refusal = lastRefusal()};
    }
    return {.presence = S_ISREG(status.st_mode) ? FilePresence::File : FilePresence::Other,
            .length = 0,
            .refusal = std::nullopt};
}

#endif

class OpenedFileProxy {
public:
    explicit OpenedFileProxy(NativeFile file) noexcept : m_file(file) {}
    ~OpenedFileProxy() {
        if (isOpen()) {
            closeFile(m_file);
        }
    }
    GDL_NON_COPYABLE_NON_MOVABLE(OpenedFileProxy);

    bool isOpen() const noexcept { return m_file != kNoFile; }
    NativeFile get() const noexcept { return m_file; }
    NativeFile release() noexcept { return std::exchange(m_file, kNoFile); }

private:
    NativeFile m_file;
};

FileLockProbe probeOpened(NativeFile file, bool writable) {
    if (!isLockable(lookOf(file).presence)) {
        return {.present = true, .held = false, .writable = false};
    }
    if (lockAtOnce(file, LockSharing::Shared)) {
        unlock(file);
        return {.present = true, .held = false, .writable = writable};
    }
    const bool held = lastRefusal().meaning() == RefusalMeaning::Held;
    return {.present = true, .held = held, .writable = writable};
}

} // namespace

HeldFileLock::HeldFileLock(NativeFile locked) noexcept : m_file(locked) {}

HeldFileLock::HeldFileLock(HeldFileLock&& other) noexcept
    : m_file(std::exchange(other.m_file, kNoFile)) {}

HeldFileLock& HeldFileLock::operator=(HeldFileLock&& other) noexcept {
    if (this != &other) {
        letGo();
        m_file = std::exchange(other.m_file, kNoFile);
    }
    return *this;
}

HeldFileLock::~HeldFileLock() {
    letGo();
}

void HeldFileLock::letGo() noexcept {
    if (m_file != kNoFile) {
        unlock(m_file);
        closeFile(std::exchange(m_file, kNoFile));
    }
}

#ifdef _WIN32
bool HeldFileLock::stillAt(const std::filesystem::path& path) const {
    const OpenedFileProxy named(openNamedEntry(path));
    return m_file != kNoFile && named.isOpen() && isSameFile(m_file, named.get());
}
#else
bool HeldFileLock::stillAt(const std::filesystem::path& path) const {
    struct stat locked {};
    struct stat named {};
    return m_file != kNoFile && fstat(m_file, &locked) == 0 && lstat(path.c_str(), &named) == 0 &&
           locked.st_dev == named.st_dev && locked.st_ino == named.st_ino;
}
#endif

FileLockOutcome FileLockAdapter::outcomeOfOpening(FilePresence presence,
                                                  SystemRefusal refusal) noexcept {
    switch (presence) {
    case FilePresence::Link: return FileLockOutcome::Link;
    case FilePresence::Folder:
    case FilePresence::Other: return FileLockOutcome::NotAFile;
    default: break;
    }
    return refusal.meaning() == RefusalMeaning::Held ? FileLockOutcome::Held
                                                     : FileLockOutcome::CannotOpen;
}

FileLockOutcome FileLockAdapter::outcomeOfLocking(SystemRefusal refusal) noexcept {
    return refusal.meaning() == RefusalMeaning::Held ? FileLockOutcome::Held
                                                     : FileLockOutcome::CannotLock;
}

FileLockAttempt FileLockAdapter::tryLock(const std::filesystem::path& path) {
    OpenedFileProxy file(openLockFile(path, LockFileOpening::MadeWhenAbsent));
    if (!file.isOpen()) {
        const SystemRefusal refusal = lastRefusal();
        return unlocked(outcomeOfOpening(FilePresenceAdapter::look(path).presence, refusal),
                        refusal);
    }
    const FileLook found = lookOf(file.get());
    if (!isLockable(found.presence)) {
        return unlocked(outcomeOfOpening(found.presence, found.refusal.value_or(SystemRefusal{})),
                        found.refusal);
    }
    if (!lockAtOnce(file.get(), LockSharing::Exclusive)) {
        const SystemRefusal refusal = lastRefusal();
        return unlocked(outcomeOfLocking(refusal), refusal);
    }
    return secondLook(HeldFileLock(file.release()), path);
}

FileLockAttempt FileLockAdapter::secondLook(HeldFileLock lock, const std::filesystem::path& path) {
    if (!lock.stillAt(path)) {
        return unlocked(FileLockOutcome::Moved, std::nullopt);
    }
    return {.outcome = FileLockOutcome::Taken, .refusal = std::nullopt, .lock = std::move(lock)};
}

FileLockProbe FileLockAdapter::probe(const std::filesystem::path& path) {
    const OpenedFileProxy written(openLockFile(path, LockFileOpening::ToWrite));
    if (written.isOpen()) {
        return probeOpened(written.get(), true);
    }
    const SystemRefusal refusal = lastRefusal();
    const FilePresence presence = FilePresenceAdapter::look(path).presence;
    if (refusal.meaning() == RefusalMeaning::Gone || isMissing(presence)) {
        return {};
    }
    if (outcomeOfOpening(presence, refusal) == FileLockOutcome::Held) {
        return {.present = true, .held = true, .writable = true};
    }
    const OpenedFileProxy readOnly(openLockFile(path, LockFileOpening::ToRead));
    return readOnly.isOpen() ? probeOpened(readOnly.get(), false)
                             : FileLockProbe{.present = true, .held = false, .writable = false};
}

} // namespace gdl
