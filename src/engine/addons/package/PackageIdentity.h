#pragma once

#include <array>
#include <vector>

#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

namespace gdl {

struct PackageId {
    std::array<u8, PackageLimits::kHashBytes> bytes{};

    bool operator==(const PackageId& other) const = default;
};

struct PackageChunkTable {
    std::vector<u8> hashes;

    bool operator==(const PackageChunkTable& other) const = default;
};

struct PackageIdentity {
    PackageId id;
    PackageChunkTable chunkTable;
};

} // namespace gdl
