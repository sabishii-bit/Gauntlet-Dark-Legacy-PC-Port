#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/core/Types.h"

#include "game/addons/AddonCheckCommand.h"

namespace gdl::test {

struct FileRecipe {
    std::optional<std::vector<u8>> bytes = std::nullopt;
    game::PackageIntake intake = &PackageIntakeFacade::read;
    bool reportFolderExists = true;
};

class FileRecipeFactory {
public:
    static FileRecipe create(std::string_view input);
};

} // namespace gdl::test
