#pragma once

#include <filesystem>
#include <optional>
#include <vector>

#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class FilePresence : u8 {
    File,
    Folder,
    Link,
    NotLocal,
    Other,
    Absent,
    FolderAbsent,
    Unreadable
};

struct FileLook {
    FilePresence presence = FilePresence::Unreadable;
    u64 length = 0;
    std::optional<SystemRefusal> refusal;

    bool operator==(const FileLook&) const = default;
};

struct ListedName {
    std::filesystem::path name;
    FileLook look;

    bool operator==(const ListedName&) const = default;
};

struct FolderLook {
    FileLook folder;
    std::vector<ListedName> names;

    bool isComplete() const noexcept { return folder.presence == FilePresence::Folder; }
};

class FilePresenceAdapter {
public:
    static FileLook look(const std::filesystem::path& path);
    static FolderLook list(const std::filesystem::path& folder);
    static FilePresence presenceOfMarks(u32 attributes, u32 reparseTag) noexcept;
};

} // namespace gdl
