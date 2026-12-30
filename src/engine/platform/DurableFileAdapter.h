#pragma once

#include <filesystem>
#include <optional>
#include <span>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

struct DurableFileCreation;

class DurableFileAdapter {
public:
    static DurableFileCreation create(const std::filesystem::path& path);

    DurableFileAdapter(DurableFileAdapter&& other) noexcept;
    DurableFileAdapter& operator=(DurableFileAdapter&& other) noexcept;
    ~DurableFileAdapter();
    GDL_NON_COPYABLE(DurableFileAdapter);

    FileChange write(std::span<const u8> bytes);
    FileChange flush();
    FileChange close();
    HeldFileLock holdAt(const std::filesystem::path& path) const;

private:
#ifdef _WIN32
    using NativeFile = void*;
#else
    using NativeFile = int;
#endif

    explicit DurableFileAdapter(NativeFile created) noexcept;

    FileChange answer() const;

    NativeFile m_file;
    std::optional<SystemRefusal> m_refusal;
};

struct DurableFileCreation {
    FileChange change;
    std::optional<DurableFileAdapter> file;
};

} // namespace gdl
