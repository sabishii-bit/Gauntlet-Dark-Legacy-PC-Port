#pragma once

#include <string_view>

#include "engine/addons/packing/HostileFolderBuilder.h"

namespace gdl::test {

class FolderRecipeFactory {
public:
    static void create(std::string_view input, HostileFolderBuilder& folder);
};

} // namespace gdl::test
