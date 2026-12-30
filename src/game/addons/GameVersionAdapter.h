#pragma once

#include <string>
#include <string_view>

#include "engine/addons/package/PackageManifest.h"

namespace gdl::game {

class GameVersionAdapter {
public:
    static VersionNumbers numbersOf(std::string_view version);
    static std::string textOf(const VersionNumbers& version);
};

} // namespace gdl::game
