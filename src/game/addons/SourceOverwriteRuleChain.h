#pragma once

#include <filesystem>

namespace gdl::game {

class SourceOverwriteRuleChain {
public:
    static bool refuses(const std::filesystem::path& projectFolder,
                        const std::filesystem::path& output);
};

} // namespace gdl::game
