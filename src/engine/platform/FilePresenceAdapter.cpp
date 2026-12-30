#include "engine/platform/FilePresenceAdapter.h"

#include <algorithm>
#include <array>
#include <optional>

#ifdef _WIN32
#include <memory>
#include <string_view>
#include <utility>

#include <windows.h> // IWYU pragma: keep
#else
#include <cerrno>
#include <system_error>

#include <sys/stat.h>
#endif

namespace gdl {

namespace {

constexpr u32 kFolderMark = 0x10;
constexpr u32 kReparseMark = 0x400;
constexpr u32 kOfflineMark = 0x1000;
constexpr u32 kRecallOnOpenMark = 0x40000;
constexpr u32 kRecallOnDataAccessMark = 0x400000;
constexpr u32 kJunctionTag = 0xA0000003;
constexpr u32 kSymbolicLinkTag = 0xA000000C;

struct PresenceMark {
    u32 attribute = 0;
    std::optional<u32> reparseTag;
    FilePresence presence = FilePresence::Other;
};

constexpr std::array kPresenceMarks{
    PresenceMark{
        .attribute = kReparseMark, .reparseTag = kSymbolicLinkTag, .presence = FilePresence::Link},
    PresenceMark{
        .attribute = kReparseMark, .reparseTag = kJunctionTag, .presence = FilePresence::Link},
    PresenceMark{
        .attribute = kFolderMark, .reparseTag = std::nullopt, .presence = FilePresence::Folder},
    PresenceMark{
        .attribute = kOfflineMark, .reparseTag = std::nullopt, .presence = FilePresence::NotLocal},
    PresenceMark{.attribute = kRecallOnOpenMark,
                 .reparseTag = std::nullopt,
                 .presence = FilePresence::NotLocal},
    PresenceMark{.attribute = kRecallOnDataAccessMark,
                 .reparseTag = std::nullopt,
                 .presence = FilePresence::NotLocal}};

FileLook unreadable(u32 number) {
    return {.presence = FilePresence::Unreadable,
            .length = 0,
            .refusal = SystemRefusal{.number = number}};
}

FileLook standing(FilePresence presence, u64 length) {
    const bool hasLength = presence == FilePresence::File || presence == FilePresence::NotLocal;
    return {.presence = presence, .length = hasLength ? length : 0, .refusal = std::nullopt};
}

std::filesystem::path withoutLastSeparator(std::filesystem::path path) {
    while (!path.has_filename() && path.has_relative_path()) {
        path = path.parent_path();
    }
    return path;
}

void sortByName(std::vector<ListedName>& names) {
    std::ranges::sort(names, [](const ListedName& left, const ListedName& right) {
        return left.name.native() < right.name.native();
    });
}

} // namespace

FilePresence FilePresenceAdapter::presenceOfMarks(u32 attributes, u32 reparseTag) noexcept {
    for (const PresenceMark& mark : kPresenceMarks) {
        if ((attributes & mark.attribute) != 0 &&
            mark.reparseTag.value_or(reparseTag) == reparseTag) {
            return mark.presence;
        }
    }
    return FilePresence::File;
}

#ifdef _WIN32
namespace {

constexpr std::wstring_view kSearchCharacters = L"*?<>\"";
constexpr u32 kHighWordShift = 32;

struct SearchCloser {
    void operator()(HANDLE search) const { FindClose(search); }
};

using Search = std::unique_ptr<void, SearchCloser>;

Search beginSearch(const std::filesystem::path& pattern, WIN32_FIND_DATAW& entry) {
    HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
    return Search(search == INVALID_HANDLE_VALUE ? nullptr : search);
}

FileLook lookOfEntry(const WIN32_FIND_DATAW& entry) {
    const u64 length = (static_cast<u64>(entry.nFileSizeHigh) << kHighWordShift) |
                       static_cast<u64>(entry.nFileSizeLow);
    return standing(FilePresenceAdapter::presenceOfMarks(entry.dwFileAttributes, entry.dwReserved0),
                    length);
}

FileLook lookOfRefusal(u32 number) {
    switch (number) {
    case ERROR_FILE_NOT_FOUND: return standing(FilePresence::Absent, 0);
    case ERROR_PATH_NOT_FOUND:
    case ERROR_DIRECTORY: return standing(FilePresence::FolderAbsent, 0);
    default: return unreadable(number);
    }
}

bool isUnlistedFolder(const std::filesystem::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

bool isOwnOrParentFolder(std::wstring_view name) {
    return name == L"." || name == L"..";
}

} // namespace

FileLook FilePresenceAdapter::look(const std::filesystem::path& path) {
    const std::filesystem::path named = withoutLastSeparator(path);
    if (named.filename().native().find_first_of(kSearchCharacters) != std::wstring::npos) {
        return unreadable(ERROR_INVALID_NAME);
    }
    WIN32_FIND_DATAW entry{};
    if (beginSearch(named, entry)) {
        return lookOfEntry(entry);
    }
    const FileLook refused = lookOfRefusal(GetLastError());
    return isUnlistedFolder(named) ? standing(FilePresence::Folder, 0) : refused;
}

FolderLook FilePresenceAdapter::list(const std::filesystem::path& folder) {
    FolderLook listing{.folder = look(folder), .names = {}};
    if (!listing.isComplete()) {
        return listing;
    }
    WIN32_FIND_DATAW entry{};
    const std::filesystem::path pattern = folder / L"*";
    const Search search = beginSearch(pattern, entry);
    bool more = search != nullptr;
    while (more) {
        std::filesystem::path name(static_cast<const wchar_t*>(entry.cFileName));
        if (!isOwnOrParentFolder(name.native())) {
            listing.names.push_back({.name = std::move(name), .look = lookOfEntry(entry)});
        }
        more = FindNextFileW(search.get(), &entry) != FALSE;
    }
    const DWORD ending = GetLastError();
    if (ending != ERROR_NO_MORE_FILES) {
        return {.folder = unreadable(ending), .names = {}};
    }
    sortByName(listing.names);
    return listing;
}
#else
namespace {

FilePresence presenceOfMode(mode_t mode) {
    if (S_ISREG(mode)) {
        return FilePresence::File;
    }
    if (S_ISDIR(mode)) {
        return FilePresence::Folder;
    }
    return S_ISLNK(mode) ? FilePresence::Link : FilePresence::Other;
}

bool standsInFolder(const std::filesystem::path& path) {
    const std::filesystem::path parent = path.has_parent_path() ? path.parent_path() : ".";
    std::error_code refused;
    return std::filesystem::is_directory(parent, refused);
}

} // namespace

FileLook FilePresenceAdapter::look(const std::filesystem::path& path) {
    const std::filesystem::path named = withoutLastSeparator(path);
    struct stat status {};
    if (lstat(named.c_str(), &status) == 0) {
        return standing(presenceOfMode(status.st_mode), static_cast<u64>(status.st_size));
    }
    const int number = errno;
    if (number != ENOENT && number != ENOTDIR) {
        return unreadable(static_cast<u32>(number));
    }
    return standing(standsInFolder(named) ? FilePresence::Absent : FilePresence::FolderAbsent, 0);
}

FolderLook FilePresenceAdapter::list(const std::filesystem::path& folder) {
    FolderLook listing{.folder = look(folder), .names = {}};
    if (!listing.isComplete()) {
        return listing;
    }
    std::error_code refused;
    std::filesystem::directory_iterator entry(folder, refused);
    while (!refused && entry != std::filesystem::directory_iterator()) {
        const std::filesystem::path& path = entry->path();
        listing.names.push_back({.name = path.filename(), .look = look(path)});
        entry.increment(refused);
    }
    if (refused) {
        return {.folder = unreadable(static_cast<u32>(refused.value())), .names = {}};
    }
    sortByName(listing.names);
    return listing;
}
#endif

} // namespace gdl
