#include "game/netplay/AssetDigest.h"

#include <array>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/Sha256.h"
#include "engine/platform/FileIdentity.h"
#include "engine/platform/Paths.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace gdl::game {
namespace {
constexpr std::string_view kTreeTag = "gdl-native-tree-v1";
constexpr std::string_view kStampsTag = "gdl-native-stamps-v1";
constexpr usize kReadChunk = usize{1024} * 1024;
void number(Sha256& hash, u64 value, usize width) {
    std::array<u8, 8> bytes{};
    for (usize i = 0; i < width; ++i) {
        bytes[i] = static_cast<u8>(value >> (i * 8));
    }
    hash.update(std::span(bytes).first(width));
}
void text(Sha256& hash, std::string_view value) {
    hash.update(std::vector<u8>(value.begin(), value.end()));
}
/** Opens a hash with its framing tag and a terminating zero. */
void tag(Sha256& hash, std::string_view value) {
    text(hash, value);
    hash.update(std::array<u8, 1>{0});
}
void check(const std::stop_token& stop) {
    if (stop.stop_requested()) {
        throw std::runtime_error("Asset check cancelled");
    }
}
/** The tree's files by case-folded relative name. Refuses links, files that are neither
 * regular files nor folders, non-ASCII names and names differing only in case. */
std::map<std::string, std::filesystem::path> nativeTreeFiles(const std::filesystem::path& root,
                                                             const std::stop_token& stop) {
    std::map<std::string, std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        check(stop);
        bool linked = entry.is_symlink(); // NOLINT(misc-const-correctness): Windows also tests
                                          // reparse-point attributes
#ifdef _WIN32
        const auto attributes = GetFileAttributesW(entry.path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            throw std::runtime_error("Cannot inspect native asset");
        }
        linked |= (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#endif
        if (linked) {
            throw std::runtime_error("Linked assets are not supported for online play");
        }
        if (entry.is_directory()) {
            continue;
        }
        if (!entry.is_regular_file()) {
            throw std::runtime_error("Unsupported native asset file");
        }
        auto name = paths::genericUtf8(entry.path().lexically_relative(root));
        for (auto& c : name) {
            // Retail paths are ASCII. Reject non-ASCII mods instead of applying a different
            // locale-specific fold from the launcher's Unicode casefold.
            if (static_cast<u8>(c) >= 128) {
                throw std::runtime_error("Online asset paths must use ASCII names");
            }
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c + ('a' - 'A'));
            }
        }
        if (!files.emplace(name, entry.path()).second) {
            throw std::runtime_error("Ambiguous native asset casing");
        }
    }
    if (files.empty()) {
        throw std::runtime_error("No native assets found");
    }
    return files;
}
/** What a file looks like from outside: enough to see that it changed without reading it. */
struct FileStamp {
    u64 size = 0;
    std::filesystem::file_time_type time;
    std::optional<FileIdentity> identity;
};
FileStamp stamp(const std::filesystem::path& path) {
    return {std::filesystem::file_size(path), std::filesystem::last_write_time(path),
            fileIdentity(path)};
}
void addStamp(Sha256& stamps, std::string_view name, const FileStamp& file) {
    number(stamps, name.size(), 4);
    text(stamps, name);
    number(stamps, file.size, 8);
    number(stamps, static_cast<u64>(file.time.time_since_epoch().count()), 8);
    number(stamps, file.identity ? 1 : 0, 1);
    if (file.identity) {
        number(stamps, file.identity->changed, 8);
        number(stamps, file.identity->volume, 8);
        stamps.update(file.identity->file);
    }
}
} // namespace
HashedNativeTree nativeTreeDigest(const std::filesystem::path& root, const std::stop_token& stop) {
    const auto files = nativeTreeFiles(root, stop);
    Sha256 digest;
    tag(digest, kTreeTag);
    Sha256 stamps;
    tag(stamps, kStampsTag);
    std::vector<u8> buffer(kReadChunk);
    for (const auto& [name, path] : files) {
        check(stop);
        // Taken before the read, so a file replaced while it is read can only leave stamps
        // that will not match again, never stamps that vouch for bytes not hashed.
        const FileStamp before = stamp(path);
        FileStream file(path);
        Sha256 content;
        while (const auto count = file.read(buffer)) {
            check(stop);
            content.update(std::span(buffer).first(count));
        }
        if (before.size != std::filesystem::file_size(path) ||
            before.time != std::filesystem::last_write_time(path)) {
            throw std::runtime_error("Native assets changed during verification");
        }
        number(digest, name.size(), 4);
        text(digest, name);
        number(digest, before.size, 8);
        digest.update(content.finish());
        addStamp(stamps, name, before);
    }
    return {digest.hex(), stamps.hex()};
}
std::string assetDigest(const std::filesystem::path& root, const std::stop_token& stop) {
    return nativeTreeDigest(root, stop).digest;
}
std::string assetStamps(const std::filesystem::path& root, const std::stop_token& stop) {
    const auto files = nativeTreeFiles(root, stop);
    Sha256 stamps;
    tag(stamps, kStampsTag);
    for (const auto& [name, path] : files) {
        check(stop);
        addStamp(stamps, name, stamp(path));
    }
    return stamps.hex();
}
} // namespace gdl::game
