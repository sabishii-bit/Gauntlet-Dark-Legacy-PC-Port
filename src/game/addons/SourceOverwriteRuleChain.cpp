#include "game/addons/SourceOverwriteRuleChain.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string_view>
#include <system_error>

#include "engine/addons/packing/ProjectFolderIterator.h"

namespace gdl::game {

namespace {

constexpr std::array<std::string_view, 2> kSourceFolders{"local", "shared"};

} // namespace

bool SourceOverwriteRuleChain::refuses(const std::filesystem::path& projectFolder,
                                       const std::filesystem::path& output) {
    std::error_code unknown;
    if (!std::filesystem::is_directory(projectFolder, unknown)) {
        return false;
    }
    const std::filesystem::path home = std::filesystem::weakly_canonical(projectFolder, unknown);
    const std::filesystem::path place =
        std::filesystem::weakly_canonical(std::filesystem::absolute(output, unknown), unknown);
    const std::filesystem::path inside = place.lexically_relative(home);
    return inside == kProjectManifestName ||
           (!inside.empty() && std::ranges::contains(kSourceFolders, *inside.begin()));
}

} // namespace gdl::game
