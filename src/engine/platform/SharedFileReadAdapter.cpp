#include "engine/platform/SharedFileReadAdapter.h"

#include <algorithm>
#include <utility>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <bit>
#include <cerrno>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace gdl {

namespace {

#ifdef _WIN32
using NativeFile = HANDLE;
constexpr usize kMostBytesInOneCall = usize{1} << 30;
constexpr u32 kHighWordShift = 32;

SystemRefusal lastRefusal() {
    return {.number = GetLastError()};
}
#else
using NativeFile = int;

SystemRefusal lastRefusal() {
    return {.number = static_cast<u32>(errno)};
}
#endif

FileLook unreadable(SystemRefusal refusal) {
    return {.presence = FilePresence::Unreadable, .length = 0, .refusal = refusal};
}

FileLook lookAtRefusedName(const std::filesystem::path& path, SystemRefusal refusal) {
    const FileLook named = FilePresenceAdapter::look(path);
    const bool saysNothingMore =
        named.presence == FilePresence::File || named.presence == FilePresence::Unreadable;
    return saysNothingMore ? unreadable(refusal) : named;
}

} // namespace

class SharedFileReadAdapter::OpenedFile {
public:
    explicit OpenedFile(const std::filesystem::path& path);
    ~OpenedFile();
    GDL_NON_COPYABLE_NON_MOVABLE(OpenedFile);

    bool isOpen() const noexcept;
    FileLook look() const;
    std::optional<FileNumber> number() const;
    FileReading readPiece(u64 offset, std::span<u8> window) const;

private:
    NativeFile m_file;
};

#ifdef _WIN32
SharedFileReadAdapter::OpenedFile::OpenedFile(const std::filesystem::path& path)
    : m_file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)) {}

SharedFileReadAdapter::OpenedFile::~OpenedFile() {
    if (isOpen()) {
        CloseHandle(m_file);
    }
}

bool SharedFileReadAdapter::OpenedFile::isOpen() const noexcept {
    return m_file != INVALID_HANDLE_VALUE;
}

FileLook SharedFileReadAdapter::OpenedFile::look() const {
    if (GetFileType(m_file) != FILE_TYPE_DISK) {
        return {.presence = FilePresence::Other, .length = 0, .refusal = std::nullopt};
    }
    BY_HANDLE_FILE_INFORMATION facts{};
    if (GetFileInformationByHandle(m_file, &facts) == FALSE) {
        return unreadable(lastRefusal());
    }
    FILE_ATTRIBUTE_TAG_INFO mark{};
    if ((facts.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
        GetFileInformationByHandleEx(m_file, FileAttributeTagInfo, &mark, sizeof(mark)) == FALSE) {
        return unreadable(lastRefusal());
    }
    return {.presence =
                FilePresenceAdapter::presenceOfMarks(facts.dwFileAttributes, mark.ReparseTag),
            .length = (static_cast<u64>(facts.nFileSizeHigh) << kHighWordShift) |
                      static_cast<u64>(facts.nFileSizeLow),
            .refusal = std::nullopt};
}

std::optional<FileNumber> SharedFileReadAdapter::OpenedFile::number() const {
    FILE_ID_INFO id{};
    if (GetFileInformationByHandleEx(m_file, FileIdInfo, &id, sizeof(id)) == FALSE) {
        return std::nullopt;
    }
    FileNumber number{.volume = id.VolumeSerialNumber, .file = {}};
    std::ranges::copy(id.FileId.Identifier, number.file.begin());
    return number;
}

FileReading SharedFileReadAdapter::OpenedFile::readPiece(u64 offset, std::span<u8> window) const {
    OVERLAPPED place{};
    place.Offset = static_cast<DWORD>(offset);
    place.OffsetHigh = static_cast<DWORD>(offset >> kHighWordShift);
    const auto wanted = static_cast<DWORD>(std::min(window.size(), kMostBytesInOneCall));
    DWORD given = 0;
    if (ReadFile(m_file, window.data(), wanted, &given, &place) == FALSE) {
        return {.outcome = FileReadOutcome::Refused, .bytes = 0, .refusal = lastRefusal()};
    }
    return {.outcome = FileReadOutcome::Whole, .bytes = given, .refusal = std::nullopt};
}
#else
namespace {

FilePresence presenceOfOpened(mode_t mode) {
    if (S_ISREG(mode)) {
        return FilePresence::File;
    }
    return S_ISDIR(mode) ? FilePresence::Folder : FilePresence::Other;
}

} // namespace

SharedFileReadAdapter::OpenedFile::OpenedFile(const std::filesystem::path& path)
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    : m_file(::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)) {}

SharedFileReadAdapter::OpenedFile::~OpenedFile() {
    if (isOpen()) {
        ::close(m_file);
    }
}

bool SharedFileReadAdapter::OpenedFile::isOpen() const noexcept {
    return m_file >= 0;
}

FileLook SharedFileReadAdapter::OpenedFile::look() const {
    struct stat status {};
    if (fstat(m_file, &status) != 0) {
        return unreadable(lastRefusal());
    }
    const FilePresence presence = presenceOfOpened(status.st_mode);
    return {.presence = presence,
            .length = presence == FilePresence::File ? static_cast<u64>(status.st_size) : 0,
            .refusal = std::nullopt};
}

std::optional<FileNumber> SharedFileReadAdapter::OpenedFile::number() const {
    struct stat status {};
    if (fstat(m_file, &status) != 0) {
        return std::nullopt;
    }
    FileNumber number{.volume = static_cast<u64>(status.st_dev), .file = {}};
    const auto inode = std::bit_cast<std::array<u8, sizeof(u64)>>(static_cast<u64>(status.st_ino));
    std::ranges::copy(inode, number.file.begin());
    return number;
}

FileReading SharedFileReadAdapter::OpenedFile::readPiece(u64 offset, std::span<u8> window) const {
    ssize_t given = -1;
    do {
        given = pread(m_file, window.data(), window.size(), static_cast<off_t>(offset));
    } while (given < 0 && errno == EINTR);
    if (given < 0) {
        return {.outcome = FileReadOutcome::Refused, .bytes = 0, .refusal = lastRefusal()};
    }
    return {.outcome = FileReadOutcome::Whole,
            .bytes = static_cast<usize>(given),
            .refusal = std::nullopt};
}
#endif

SharedFileOpening SharedFileReadAdapter::open(const std::filesystem::path& path) {
    auto file = std::make_unique<const OpenedFile>(path);
    if (!file->isOpen()) {
        const SystemRefusal refusal = lastRefusal();
        return {.found = lookAtRefusedName(path, refusal), .file = std::nullopt};
    }
    const FileLook found = file->look();
    if (found.presence != FilePresence::File) {
        return {.found = found, .file = std::nullopt};
    }
    return {.found = found, .file = SharedFileReadAdapter(std::move(file), found.length)};
}

SharedFileReadAdapter::SharedFileReadAdapter(std::unique_ptr<const OpenedFile> file,
                                             u64 length) noexcept
    : m_file(std::move(file)), m_length(length) {}

SharedFileReadAdapter::SharedFileReadAdapter(SharedFileReadAdapter&& other) noexcept = default;

SharedFileReadAdapter&
SharedFileReadAdapter::operator=(SharedFileReadAdapter&& other) noexcept = default;

SharedFileReadAdapter::~SharedFileReadAdapter() = default;

std::optional<FileNumber> SharedFileReadAdapter::number() const {
    return m_file->number();
}

FileReading SharedFileReadAdapter::readAt(u64 offset, std::span<u8> window) const {
    const u64 left = m_length - std::min(offset, m_length);
    const auto wanted =
        window.first(static_cast<usize>(std::min(left, static_cast<u64>(window.size()))));
    FileReading reading;
    while (reading.bytes < wanted.size()) {
        const FileReading piece =
            m_file->readPiece(offset + reading.bytes, wanted.subspan(reading.bytes));
        reading.bytes += piece.bytes;
        if (piece.outcome == FileReadOutcome::Refused) {
            return {.outcome = piece.outcome, .bytes = reading.bytes, .refusal = piece.refusal};
        }
        if (piece.bytes == 0) {
            reading.outcome = FileReadOutcome::CutShort;
            return reading;
        }
    }
    return reading;
}

} // namespace gdl
