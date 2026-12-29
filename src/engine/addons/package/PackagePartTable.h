#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/NameRuleChain.h"
#include "engine/core/Types.h"

namespace gdl {

struct PackagePart {
    std::string name;
    u64 place = 0;
    u32 bytes = 0;
    std::optional<PartFolder> folder = std::nullopt;

    bool operator==(const PackagePart& other) const = default;
};

struct PackagePartTable {
    std::vector<PackagePart> parts;

    std::optional<usize> indexOfPart(std::string_view name) const;

    bool operator==(const PackagePartTable& other) const = default;
};

} // namespace gdl
