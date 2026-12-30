#pragma once

#include <filesystem>

#include "engine/core/Types.h"

namespace gdl {

enum class FolderAncestry : u8 { Inside, Outside, CannotTell };

class FolderAncestryVisitor {
public:
    explicit FolderAncestryVisitor(std::filesystem::path folder);

    FolderAncestry visit(const std::filesystem::path& path) const;

private:
    std::filesystem::path m_folder;
};

} // namespace gdl
