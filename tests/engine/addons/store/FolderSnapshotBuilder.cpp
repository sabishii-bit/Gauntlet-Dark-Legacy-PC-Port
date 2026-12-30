#include "engine/addons/store/FolderSnapshotBuilder.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/Sha256.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/Paths.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl::test {

namespace {

constexpr std::array<std::string_view, 8> kKindWords{
    "file", "folder", "link", "file-not-local", "other", "absent", "folder-absent", "unreadable"};

std::string_view wordOf(FilePresence kind) {
    return kKindWords.at(std::to_underlying(kind));
}

[[noreturn]] void refusePicture(const std::filesystem::path& path, const FileLook& look) {
    throw FileError(std::format("cannot take a picture of {}", paths::utf8(path)),
                    static_cast<s32>(look.refusal.value_or(SystemRefusal{}).number));
}

void refuseUnreadable(const std::filesystem::path& path, const FileLook& look) {
    if (look.presence == FilePresence::Unreadable) {
        refusePicture(path, look);
    }
}

std::string digestOf(const std::filesystem::path& path, FilePresence kind) {
    if (kind != FilePresence::File && kind != FilePresence::NotLocal) {
        return {};
    }
    Sha256 digest;
    digest.update(readFile(path));
    return digest.hex();
}

} // namespace

std::ostream& operator<<(std::ostream& out, const FolderSnapshot& snapshot) {
    out << wordOf(snapshot.folder);
    for (const SnapshotEntry& entry : snapshot.entries) {
        out << '\n' << paths::genericUtf8(entry.name) << ' ' << wordOf(entry.kind);
        if (!entry.digest.empty()) {
            out << ' ' << entry.digest;
        }
    }
    return out;
}

FolderSnapshot FolderSnapshotBuilder::build(const std::filesystem::path& folder) {
    FolderSnapshot snapshot;
    std::vector<std::filesystem::path> unlisted{std::filesystem::path{}};
    while (!unlisted.empty()) {
        const std::filesystem::path inside = std::move(unlisted.back());
        unlisted.pop_back();
        const std::filesystem::path place = inside.empty() ? folder : folder / inside;
        const FolderLook listing = FilePresenceAdapter::list(place);
        refuseUnreadable(place, listing.folder);
        if (inside.empty()) {
            snapshot.folder = listing.folder.presence;
        } else if (!listing.isComplete()) {
            refusePicture(place, listing.folder);
        }
        for (const auto& [name, look] : listing.names) {
            refuseUnreadable(place / name, look);
            snapshot.entries.push_back({.name = inside / name,
                                        .kind = look.presence,
                                        .digest = digestOf(place / name, look.presence)});
            if (look.presence == FilePresence::Folder) {
                unlisted.push_back(inside / name);
            }
        }
    }
    std::ranges::sort(snapshot.entries, {}, &SnapshotEntry::name);
    return snapshot;
}

} // namespace gdl::test
