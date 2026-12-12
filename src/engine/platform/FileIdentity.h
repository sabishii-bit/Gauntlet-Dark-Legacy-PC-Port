#pragma once

#include <array>
#include <filesystem>
#include <optional>

#include "engine/core/Types.h"

namespace gdl {
/** What tells a file apart beyond its name, size and write time: when its metadata last
 * changed, and which file on which volume it is. A file replaced by a rename changes both, even
 * when the replacement keeps the old size and write time. */
struct FileIdentity {
    u64 changed = 0; ///< the change time, in the system's own units
    u64 volume = 0;
    std::array<u8, 16> file{}; ///< the file's number on its volume
    bool operator==(const FileIdentity&) const = default;
};

/** The file's identity from one query of the system, following links; nothing where the
 * system does not offer one or the file cannot be inspected. */
std::optional<FileIdentity> fileIdentity(const std::filesystem::path& path);
} // namespace gdl
