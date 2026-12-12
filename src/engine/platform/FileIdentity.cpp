#include "engine/platform/FileIdentity.h"

#ifdef _WIN32
#include <algorithm>
#include <memory>

#include <windows.h> // IWYU pragma: keep
#else
#include <sys/stat.h>
#endif

namespace gdl {
#ifdef _WIN32
namespace {
/** Closes the handle a query opened. */
struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
} // namespace

std::optional<FileIdentity> fileIdentity(const std::filesystem::path& path) {
    // Opened for its attributes alone, so no reader or writer of the file is kept out.
    HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    const std::unique_ptr<void, HandleCloser> owned(handle);
    FILE_BASIC_INFO basic{};
    FILE_ID_INFO id{};
    if (GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) == FALSE ||
        GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) == FALSE) {
        return std::nullopt;
    }
    FileIdentity identity;
    identity.changed = static_cast<u64>(basic.ChangeTime.QuadPart);
    identity.volume = id.VolumeSerialNumber;
    std::ranges::copy(id.FileId.Identifier, identity.file.begin());
    return identity;
}
#else
namespace {
constexpr u64 kNanosecondsPerSecond = 1'000'000'000;
} // namespace

std::optional<FileIdentity> fileIdentity(const std::filesystem::path& path) {
    struct stat status {};
    if (stat(path.c_str(), &status) != 0) {
        return std::nullopt;
    }
    FileIdentity identity;
    identity.changed = (static_cast<u64>(status.st_ctim.tv_sec) * kNanosecondsPerSecond) +
                       static_cast<u64>(status.st_ctim.tv_nsec);
    identity.volume = static_cast<u64>(status.st_dev);
    const auto inode = static_cast<u64>(status.st_ino);
    for (usize i = 0; i < sizeof(inode); ++i) {
        identity.file[i] = static_cast<u8>(inode >> (i * 8));
    }
    return identity;
}
#endif
} // namespace gdl
