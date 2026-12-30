#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

struct SharedFileOpening;

struct FileNumber {
    u64 volume = 0;
    std::array<u8, 16> file{};

    bool operator==(const FileNumber&) const = default;
};

enum class FileReadOutcome : u8 { Whole, CutShort, Refused };

struct FileReading {
    FileReadOutcome outcome = FileReadOutcome::Whole;
    usize bytes = 0;
    std::optional<SystemRefusal> refusal;

    bool operator==(const FileReading&) const = default;
};

class SharedFileReadAdapter {
public:
    static SharedFileOpening open(const std::filesystem::path& path);

    SharedFileReadAdapter(SharedFileReadAdapter&& other) noexcept;
    SharedFileReadAdapter& operator=(SharedFileReadAdapter&& other) noexcept;
    ~SharedFileReadAdapter();
    GDL_NON_COPYABLE(SharedFileReadAdapter);

    u64 length() const noexcept { return m_length; }
    std::optional<FileNumber> number() const;
    FileReading readAt(u64 offset, std::span<u8> window) const;

private:
    class OpenedFile;

    SharedFileReadAdapter(std::unique_ptr<const OpenedFile> file, u64 length) noexcept;

    std::unique_ptr<const OpenedFile> m_file;
    u64 m_length = 0;
};

struct SharedFileOpening {
    FileLook found;
    std::optional<SharedFileReadAdapter> file;
};

} // namespace gdl
