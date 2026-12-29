#include "game/addons/SourceOverwriteRuleChain.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string_view>
#include <system_error>

#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/io/IniFile.h"
#include "engine/platform/Paths.h"

namespace gdl::game {

namespace {

constexpr std::array<std::string_view, 2> kSourceFolders{"local", "shared"};

std::filesystem::path resolvedPlace(const std::filesystem::path& path) {
    std::error_code unresolved;
    const std::filesystem::path place = std::filesystem::absolute(path, unresolved);
    const std::filesystem::path resolved = std::filesystem::weakly_canonical(place, unresolved);
    return unresolved ? place.lexically_normal() : resolved;
}

bool isNamed(const std::filesystem::path& path, std::string_view name) {
    return equalsIgnoringAsciiCase(paths::utf8(path), name);
}

bool isSource(const std::filesystem::path& inside) {
    return isNamed(inside, kProjectManifestName) ||
           std::ranges::any_of(kSourceFolders, [&inside](std::string_view folder) {
               return isNamed(*inside.begin(), folder);
           });
}

} // namespace

bool SourceOverwriteRuleChain::refuses(const std::filesystem::path& projectFolder,
                                       const std::filesystem::path& output) {
    std::error_code unknown;
    if (!std::filesystem::is_directory(projectFolder, unknown)) {
        return false;
    }
    const std::filesystem::path home = resolvedPlace(projectFolder);
    const std::filesystem::path place = resolvedPlace(output);
    std::filesystem::path folder = place;
    while (folder.has_relative_path()) {
        folder = folder.parent_path();
        if (folder == home || std::filesystem::equivalent(folder, projectFolder, unknown)) {
            return isSource(place.lexically_relative(folder));
        }
    }
    return false;
}

} // namespace gdl::game
