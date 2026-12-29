#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/Types.h"

namespace gdl {

struct ProjectSource {
    std::optional<std::vector<u8>> bytes = std::nullopt;
    std::optional<Finding> finding = std::nullopt;
};

class ProjectSourceAdapter {
public:
    static ProjectSource read(std::string_view folderPath, const ProjectFile& file, u64 mostBytes);
};

} // namespace gdl
