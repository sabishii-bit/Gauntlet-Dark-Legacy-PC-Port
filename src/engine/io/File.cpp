#include "engine/io/File.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <format>
#include <system_error>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

namespace gdl {

namespace {

std::FILE* openFile(const std::filesystem::path& path, const char* mode) {
#if defined(_WIN32)
    const std::string_view narrow{mode};
    const std::wstring wide(narrow.begin(), narrow.end());
    std::FILE* file = _wfopen(path.c_str(), wide.c_str());
#else
    std::FILE* file = std::fopen(path.c_str(), mode);
#endif
    if (file == nullptr) {
        const s32 systemError = errno;
        throw FileError(std::format("cannot open {}", paths::utf8(path)), systemError);
    }
    return file;
}

struct WriteOutcome {
    bool complete = false;
    s32 systemError = 0;
};

WriteOutcome writeAndClose(std::FILE* file, std::span<const u8> bytes) {
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    const s32 writeError = written ? 0 : errno;
    const bool closed = std::fclose(file) == 0;
    const s32 closeError = closed ? 0 : errno;
    return {.complete = written && closed, .systemError = written ? closeError : writeError};
}

} // namespace

std::vector<u8> readFile(const std::filesystem::path& path) {
    FileStream stream(path);
    return stream.readExact(static_cast<usize>(stream.size()));
}

void writeFile(const std::filesystem::path& path, std::span<const u8> bytes) {
    const WriteOutcome outcome = writeAndClose(openFile(path, "wb"), bytes);
    if (!outcome.complete) {
        throw FileError(std::format("cannot write {}", paths::utf8(path)), outcome.systemError);
    }
}

void writeTextFile(const std::filesystem::path& path, std::string_view text) {
    std::vector<u8> bytes(text.size());
    std::memcpy(bytes.data(), text.data(), text.size());
    writeFile(path, bytes);
}

void replaceFile(const std::filesystem::path& path, std::span<const u8> bytes) {
    static std::atomic<u64> sequence{0};
    auto temporary = path;
    temporary +=
        std::format(".{}.{}.tmp", std::chrono::steady_clock::now().time_since_epoch().count(),
                    sequence.fetch_add(1));
    const WriteOutcome outcome = writeAndClose(openFile(temporary, "wbx"), bytes);
    std::error_code error;
    if (outcome.complete) {
        std::filesystem::rename(temporary, path, error);
        if (!error) {
            return;
        }
    }
    std::error_code cleanup;
    std::filesystem::remove(temporary, cleanup);
    throw FileError(
        std::format("cannot replace {}{}", paths::utf8(path), error ? ": " + error.message() : ""),
        error ? error.default_error_condition().value() : outcome.systemError);
}

void replaceTextFile(const std::filesystem::path& path, std::string_view text) {
    replaceFile(path, std::vector<u8>(text.begin(), text.end()));
}

FileStream::FileStream(const std::filesystem::path& path)
    : m_path(path), m_file(openFile(path, "rb")) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        throw FileError(std::format("cannot size {}: {}", paths::utf8(path), ec.message()),
                        ec.default_error_condition().value());
    }
    m_size = size;
}

void FileStream::seek(u64 offset) {
    if (offset > m_size) {
        throw FileError(std::format("seek past the end of {}", paths::utf8(m_path)));
    }
    if (std::fseek(m_file.get(), static_cast<long>(offset), SEEK_SET) != 0) {
        throw FileError(std::format("seek failed in {}", paths::utf8(m_path)));
    }
    m_position = offset;
}

usize FileStream::read(std::span<u8> out) {
    const usize count = std::fread(out.data(), 1, out.size(), m_file.get());
    const s32 systemError = errno;
    if (count != out.size() && std::ferror(m_file.get()) != 0) {
        throw FileError(std::format("read failed in {}", paths::utf8(m_path)), systemError);
    }
    m_position += count;
    return count;
}

std::vector<u8> FileStream::readExact(usize count) {
    std::vector<u8> bytes(count);
    if (read(bytes) != count) {
        throw FileError(std::format("unexpected end of {}", paths::utf8(m_path)));
    }
    return bytes;
}

std::string readTextFile(const std::filesystem::path& path) {
    const std::vector<u8> bytes = readFile(path);
    return {bytes.begin(), bytes.end()};
}

} // namespace gdl
