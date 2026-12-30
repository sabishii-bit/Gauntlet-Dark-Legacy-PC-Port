#include "engine/platform/FileMoveAdapter.h"

#include <system_error>

#include "engine/platform/FilePresenceAdapter.h"

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <array>
#include <cerrno>
#include <cstdio>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gdl {

namespace {

constexpr FileChange kDone{.outcome = FileChangeOutcome::Done, .refusal = std::nullopt};
constexpr FileChange kNameTaken{.outcome = FileChangeOutcome::NameTaken, .refusal = std::nullopt};
constexpr FileChange kNothingThere{.outcome = FileChangeOutcome::NothingThere,
                                   .refusal = std::nullopt};

FileChange refused(SystemRefusal refusal) {
    return {.outcome = FileChangeOutcome::Refused, .refusal = refusal};
}

} // namespace

std::optional<u64> FileMoveAdapter::freeBytes(const std::filesystem::path& folder) {
    std::error_code refusal;
    const std::filesystem::space_info space = std::filesystem::space(folder, refusal);
    return refusal ? std::nullopt : std::optional<u64>(space.available);
}

#ifdef _WIN32
namespace {

SystemRefusal lastRefusal() {
    return {.number = GetLastError()};
}

FileChange changeOfCall(BOOL done) {
    return done != FALSE ? kDone : FileMoveAdapter::changeOfRefusal(lastRefusal());
}

} // namespace

FileChange FileMoveAdapter::changeOfRefusal(SystemRefusal refusal) noexcept {
    const bool taken =
        refusal.number == ERROR_FILE_EXISTS || refusal.number == ERROR_ALREADY_EXISTS;
    return taken ? kNameTaken : refused(refusal);
}

FileChange FileMoveAdapter::replace(const std::filesystem::path& from,
                                    const std::filesystem::path& to) {
    return changeOfCall(
        MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
}

FileChange FileMoveAdapter::moveToFreeName(const std::filesystem::path& from,
                                           const std::filesystem::path& to) {
    return changeOfCall(MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH));
}

FileChange FileMoveAdapter::remove(const std::filesystem::path& path) {
    const FileLook look = FilePresenceAdapter::look(path);
    switch (look.presence) {
    case FilePresence::Folder: return refused({.number = ERROR_DIRECTORY_NOT_SUPPORTED});
    case FilePresence::Unreadable: return refused(look.refusal.value_or(SystemRefusal{}));
    default: break;
    }
    std::error_code refusal;
    if (std::filesystem::remove(path, refusal)) {
        return kDone;
    }
    return refusal ? refused({.number = static_cast<u32>(refusal.value())}) : kNothingThere;
}

FileChange FileMoveAdapter::makeFolder(const std::filesystem::path& path) {
    return changeOfCall(CreateDirectoryW(path.c_str(), nullptr));
}

FileChange FileMoveAdapter::flushFolder(const std::filesystem::path& /*folder*/) {
    return kDone;
}
#else
namespace {

constexpr mode_t kFolderMode = 0777;

constexpr std::array<FileMoveAdapter::MoveWay, 3> kMoveWays{
    FileMoveAdapter::moveByFlag, FileMoveAdapter::moveByLink, FileMoveAdapter::moveAfterLook};

SystemRefusal lastRefusal() {
    return {.number = static_cast<u32>(errno)};
}

FileChange changeOfCall(int result) {
    return result == 0 ? kDone : FileMoveAdapter::changeOfRefusal(lastRefusal());
}

bool isFlagUnknown(int number) {
    return number == EINVAL || number == ENOSYS;
}

bool isLinkUnknown(int number) {
    return number == EPERM || number == EOPNOTSUPP || number == ENOSYS;
}

} // namespace

FileChange FileMoveAdapter::changeOfRefusal(SystemRefusal refusal) noexcept {
    const bool taken = refusal.number == EEXIST;
    return taken ? kNameTaken : refused(refusal);
}

FileChange FileMoveAdapter::changeOfFolderFlush(SystemRefusal refusal) noexcept {
    const bool isUnknown = refusal.number == EINVAL || refusal.number == EBADF;
    return isUnknown ? kDone : refused(refusal);
}

FileChange FileMoveAdapter::replace(const std::filesystem::path& from,
                                    const std::filesystem::path& to) {
    return changeOfCall(::rename(from.c_str(), to.c_str()));
}

FileChange FileMoveAdapter::moveToFreeName(const std::filesystem::path& from,
                                           const std::filesystem::path& to) {
    return moveByFirstKnownWay(kMoveWays, from, to);
}

FileChange FileMoveAdapter::moveByFirstKnownWay(std::span<const MoveWay> ways,
                                                const std::filesystem::path& from,
                                                const std::filesystem::path& to) {
    for (const MoveWay way : ways) {
        if (const std::optional<FileChange> change = way(from, to)) {
            return *change;
        }
    }
    return refused({.number = ENOSYS});
}

std::optional<FileChange> FileMoveAdapter::moveByFlag(const std::filesystem::path& from,
                                                      const std::filesystem::path& to) {
    const int result = ::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE);
    if (result != 0 && isFlagUnknown(errno)) {
        return std::nullopt;
    }
    return changeOfCall(result);
}

std::optional<FileChange> FileMoveAdapter::moveByLink(const std::filesystem::path& from,
                                                      const std::filesystem::path& to) {
    const int linked = ::linkat(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), 0);
    if (linked != 0) {
        return isLinkUnknown(errno) ? std::nullopt : std::optional(changeOfCall(linked));
    }
    return dropFirstNameAfterLink(from, to);
}

FileChange FileMoveAdapter::dropFirstNameAfterLink(const std::filesystem::path& from,
                                                   const std::filesystem::path& to) {
    if (::unlink(from.c_str()) == 0 || errno == ENOENT) {
        return kDone;
    }
    const SystemRefusal refusal = lastRefusal();
    ::unlink(to.c_str());
    return refused(refusal);
}

std::optional<FileChange> FileMoveAdapter::moveAfterLook(const std::filesystem::path& from,
                                                         const std::filesystem::path& to) {
    const FileLook look = FilePresenceAdapter::look(to);
    switch (look.presence) {
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return replace(from, to);
    case FilePresence::Unreadable: return refused(look.refusal.value_or(SystemRefusal{}));
    default: return kNameTaken;
    }
}

FileChange FileMoveAdapter::remove(const std::filesystem::path& path) {
    if (::unlink(path.c_str()) == 0) {
        return kDone;
    }
    return errno == ENOENT ? kNothingThere : refused(lastRefusal());
}

FileChange FileMoveAdapter::makeFolder(const std::filesystem::path& path) {
    return changeOfCall(::mkdir(path.c_str(), kFolderMode));
}

FileChange FileMoveAdapter::flushFolder(const std::filesystem::path& folder) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    const int opened = ::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (opened < 0) {
        return refused(lastRefusal());
    }
    const FileChange flushed = ::fsync(opened) == 0 ? kDone : changeOfFolderFlush(lastRefusal());
    ::close(opened);
    return flushed;
}
#endif

} // namespace gdl
