#pragma once

#include <optional>
#include <vector>

#include "engine/addons/EscapedText.h"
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
    static ProjectSource read(const EscapedText& folderPath, const ProjectFile& file,
                              u64 mostBytes);
};

} // namespace gdl
