#pragma once

#include <filesystem>
#include <optional>

#ifndef _WIN32
#include <span>
#endif

#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class FileChangeOutcome : u8 { Done, NameTaken, NothingThere, Refused };

struct FileChange {
    FileChangeOutcome outcome = FileChangeOutcome::Done;
    std::optional<SystemRefusal> refusal;

    bool isDone() const noexcept { return outcome == FileChangeOutcome::Done; }
    bool operator==(const FileChange&) const = default;
};

class FileMoveAdapter {
public:
    static FileChange replace(const std::filesystem::path& from, const std::filesystem::path& to);
    static FileChange moveToFreeName(const std::filesystem::path& from,
                                     const std::filesystem::path& to);
    static FileChange remove(const std::filesystem::path& path);
    static FileChange makeFolder(const std::filesystem::path& path);
    static FileChange flushFolder(const std::filesystem::path& folder);
    static std::optional<u64> freeBytes(const std::filesystem::path& folder);

    static FileChange changeOfRefusal(SystemRefusal refusal) noexcept;

#ifndef _WIN32
    using MoveWay = std::optional<FileChange> (*)(const std::filesystem::path& from,
                                                  const std::filesystem::path& to);

    static FileChange moveByFirstKnownWay(std::span<const MoveWay> ways,
                                          const std::filesystem::path& from,
                                          const std::filesystem::path& to);
    static std::optional<FileChange> moveByFlag(const std::filesystem::path& from,
                                                const std::filesystem::path& to);
    static std::optional<FileChange> moveByLink(const std::filesystem::path& from,
                                                const std::filesystem::path& to);
    static FileChange dropFirstNameAfterLink(const std::filesystem::path& from,
                                             const std::filesystem::path& to);
    static std::optional<FileChange> moveAfterLook(const std::filesystem::path& from,
                                                   const std::filesystem::path& to);
    static FileChange changeOfFolderFlush(SystemRefusal refusal) noexcept;
#endif
};

} // namespace gdl
