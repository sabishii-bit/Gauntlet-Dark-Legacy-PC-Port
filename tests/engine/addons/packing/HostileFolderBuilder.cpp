#include "engine/addons/packing/HostileFolderBuilder.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#include <windows.h> // IWYU pragma: keep
#include <winioctl.h>
#endif

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "TestSupport.h"

namespace gdl::test {

#ifdef _WIN32
namespace {

struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};

struct JunctionHeader {
    u32 tag = IO_REPARSE_TAG_MOUNT_POINT;
    u16 dataBytes = 0;
    u16 reserved = 0;
    u16 targetOffset = 0;
    u16 targetBytes = 0;
    u16 shownOffset = 0;
    u16 shownBytes = 0;
};

constexpr usize kBytesBeforeData = 8;

std::vector<u8> junctionData(const std::filesystem::path& target) {
    const std::wstring shown = std::filesystem::absolute(target).make_preferred().native();
    const std::wstring real = L"\\??\\" + shown;
    std::wstring names = real;
    names.push_back(L'\0');
    names += shown;
    names.push_back(L'\0');

    JunctionHeader header;
    header.targetBytes = static_cast<u16>(real.size() * sizeof(wchar_t));
    header.shownOffset = static_cast<u16>(header.targetBytes + sizeof(wchar_t));
    header.shownBytes = static_cast<u16>(shown.size() * sizeof(wchar_t));
    const usize nameBytes = names.size() * sizeof(wchar_t);
    header.dataBytes = static_cast<u16>(sizeof(header) - kBytesBeforeData + nameBytes);

    std::vector<u8> data(sizeof(header) + nameBytes);
    std::memcpy(data.data(), &header, sizeof(header));
    std::memcpy(std::span(data).subspan(sizeof(header)).data(), names.data(), nameBytes);
    return data;
}

bool makeJunction(const std::filesystem::path& link, const std::filesystem::path& target) {
    std::filesystem::create_directory(link);
    HANDLE handle = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    const std::unique_ptr<void, HandleCloser> owned(handle);
    std::vector<u8> data = junctionData(target);
    DWORD returned = 0;
    return DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, data.data(),
                           static_cast<DWORD>(data.size()), nullptr, 0, &returned,
                           nullptr) != FALSE;
}

} // namespace
#endif

HostileFolderBuilder::HostileFolderBuilder(std::string_view name)
    : m_path(scratchDirectory(name)) {}

HostileFolderBuilder::~HostileFolderBuilder() {
    std::error_code ignored;
    std::filesystem::remove_all(m_path, ignored);
}

const std::filesystem::path& HostileFolderBuilder::path() const noexcept {
    return m_path;
}

HostileFolderBuilder& HostileFolderBuilder::file(std::string_view name, std::string_view text) {
    writeTextFile(place(name), text);
    return *this;
}

HostileFolderBuilder& HostileFolderBuilder::folder(std::string_view name) {
    std::filesystem::create_directories(place(name));
    return *this;
}

HostileFolderBuilder& HostileFolderBuilder::emptyFiles(usize count) {
    for (usize number = 0; number < count; ++number) {
        file("empty-" + std::to_string(number));
    }
    return *this;
}

bool HostileFolderBuilder::fileOfRawName(std::string_view folder,
                                         [[maybe_unused]] std::string_view bytes) {
    const std::filesystem::path holder = place(folder);
    std::filesystem::create_directory(holder);
#ifdef _WIN32
    return false;
#else
    writeTextFile(holder / bytes, "");
    return true;
#endif
}

bool HostileFolderBuilder::symbolicLink(std::string_view name,
                                        const std::filesystem::path& target) {
    std::error_code refused;
    std::filesystem::create_symlink(target, place(name), refused);
    return !refused;
}

bool HostileFolderBuilder::linkedFolder(std::string_view name,
                                        const std::filesystem::path& target) {
#ifdef _WIN32
    return makeJunction(place(name), target);
#else
    return symbolicLink(name, target);
#endif
}

std::filesystem::path HostileFolderBuilder::place(std::string_view name) {
    std::filesystem::path file = m_path / paths::fromUtf8(name);
    std::filesystem::create_directories(file.parent_path());
    return file;
}

} // namespace gdl::test
