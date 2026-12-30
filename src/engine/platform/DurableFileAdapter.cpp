#include "engine/platform/DurableFileAdapter.h"

#include <algorithm>
#include <utility>

#include "engine/platform/FilePresenceAdapter.h"

#ifdef _WIN32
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

constexpr usize kLargestPiece = 0x40000000;

#ifdef _WIN32
constexpr HANDLE kNoFile = nullptr;

SystemRefusal lastRefusal() {
    return {.number = GetLastError()};
}

HANDLE createNew(const std::filesystem::path& path) {
    HANDLE created = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    return created == INVALID_HANDLE_VALUE ? kNoFile : created;
}

usize writePiece(HANDLE file, std::span<const u8> piece) {
    DWORD written = 0;
    if (WriteFile(file, piece.data(), static_cast<DWORD>(piece.size()), &written, nullptr) ==
        FALSE) {
        return 0;
    }
    if (written == 0) {
        SetLastError(ERROR_WRITE_FAULT);
    }
    return written;
}

bool flushToDevice(HANDLE file) {
    return FlushFileBuffers(file) != FALSE;
}

bool closeFile(HANDLE file) {
    return CloseHandle(file) != FALSE;
}

HANDLE holdOpened(HANDLE file, const std::filesystem::path& path) {
    HANDLE held =
        file == kNoFile
            ? INVALID_HANDLE_VALUE
            : CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    return held == INVALID_HANDLE_VALUE ? kNoFile : held;
}
#else
constexpr int kNoFile = -1;
constexpr mode_t kFileMode = 0666;

SystemRefusal lastRefusal() {
    return {.number = static_cast<u32>(errno)};
}

int createNew(const std::filesystem::path& path) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    return ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, kFileMode);
}

usize writePiece(int file, std::span<const u8> piece) {
    ssize_t written = ::write(file, piece.data(), piece.size());
    while (written < 0 && errno == EINTR) {
        written = ::write(file, piece.data(), piece.size());
    }
    if (written == 0) {
        errno = EIO;
    }
    return written > 0 ? static_cast<usize>(written) : 0;
}

bool flushToDevice(int file) {
    return ::fsync(file) == 0;
}

bool closeFile(int file) {
    return ::close(file) == 0;
}

int holdOpened(int file, const std::filesystem::path& /*path*/) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    const int held = ::fcntl(file, F_DUPFD_CLOEXEC, 0);
    ::flock(held, LOCK_EX | LOCK_NB);
    return held;
}
#endif

FileChange changeOfCreation(SystemRefusal refusal, const std::filesystem::path& path) {
    const FilePresence presence = FilePresenceAdapter::look(path).presence;
    if (presence == FilePresence::Folder || presence == FilePresence::Link) {
        return {.outcome = FileChangeOutcome::NameTaken, .refusal = std::nullopt};
    }
    return FileMoveAdapter::changeOfRefusal(refusal);
}

} // namespace

DurableFileCreation DurableFileAdapter::create(const std::filesystem::path& path) {
    const NativeFile created = createNew(path);
    if (created == kNoFile) {
        return {.change = changeOfCreation(lastRefusal(), path), .file = std::nullopt};
    }
    return {.change = {}, .file = DurableFileAdapter(created)};
}

DurableFileAdapter::DurableFileAdapter(NativeFile created) noexcept : m_file(created) {}

DurableFileAdapter::DurableFileAdapter(DurableFileAdapter&& other) noexcept
    : m_file(std::exchange(other.m_file, kNoFile)), m_refusal(other.m_refusal) {}

DurableFileAdapter& DurableFileAdapter::operator=(DurableFileAdapter&& other) noexcept {
    if (this != &other) {
        close();
        m_file = std::exchange(other.m_file, kNoFile);
        m_refusal = other.m_refusal;
    }
    return *this;
}

DurableFileAdapter::~DurableFileAdapter() {
    close();
}

FileChange DurableFileAdapter::write(std::span<const u8> bytes) {
    while (!m_refusal && !bytes.empty()) {
        const usize written =
            writePiece(m_file, bytes.first(std::min(bytes.size(), kLargestPiece)));
        if (written == 0) {
            m_refusal = lastRefusal();
        }
        bytes = bytes.subspan(written);
    }
    return answer();
}

FileChange DurableFileAdapter::flush() {
    if (!m_refusal && !flushToDevice(m_file)) {
        m_refusal = lastRefusal();
    }
    return answer();
}

FileChange DurableFileAdapter::close() {
    if (m_file != kNoFile && !closeFile(std::exchange(m_file, kNoFile)) && !m_refusal) {
        m_refusal = lastRefusal();
    }
    return answer();
}

HeldFileLock DurableFileAdapter::holdAt(const std::filesystem::path& path) const {
    return HeldFileLock(holdOpened(m_file, path));
}

FileChange DurableFileAdapter::answer() const {
    return {.outcome = m_refusal ? FileChangeOutcome::Refused : FileChangeOutcome::Done,
            .refusal = m_refusal};
}

} // namespace gdl
