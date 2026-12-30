#pragma once

#include <filesystem>
#include <ostream>
#include <string>
#include <vector>

#include "engine/platform/FilePresenceAdapter.h"

namespace gdl::test {

struct SnapshotEntry {
    std::filesystem::path name;
    FilePresence kind = FilePresence::Unreadable;
    std::string digest;

    bool operator==(const SnapshotEntry&) const = default;
};

struct FolderSnapshot {
    FilePresence folder = FilePresence::Unreadable;
    std::vector<SnapshotEntry> entries;

    bool operator==(const FolderSnapshot&) const = default;
};

std::ostream& operator<<(std::ostream& out, const FolderSnapshot& snapshot);

class FolderSnapshotBuilder {
public:
    static FolderSnapshot build(const std::filesystem::path& folder);
};

} // namespace gdl::test
