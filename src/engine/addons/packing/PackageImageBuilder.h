#pragma once

#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

struct PackageImagePart {
    std::string_view name;
    std::span<const u8> body;
};

class PackageImageBuilder {
public:
    explicit PackageImageBuilder(u64 mostFileBytes) noexcept;

    std::optional<PackageRefusal> build(std::span<const PackageImagePart> parts,
                                        std::vector<u8>& image) const;

private:
    std::optional<PackageRefusal> indexFault(std::span<const u8> headerAndIndex,
                                             u64 fileBytes) const;

    u64 m_mostFileBytes;
};

} // namespace gdl
