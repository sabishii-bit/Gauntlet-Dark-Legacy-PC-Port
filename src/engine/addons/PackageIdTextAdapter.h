#pragma once

#include <optional>
#include <string_view>

#include "engine/addons/package/PackageIdentity.h"

namespace gdl {

class PackageIdTextAdapter {
public:
    static std::optional<PackageId> fromText(std::string_view text);
};

} // namespace gdl
