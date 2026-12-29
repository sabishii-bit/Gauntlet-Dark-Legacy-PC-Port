#pragma once

#include <optional>

#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct PackageHeader {
    u16 partCount = 0;
    u32 indexBytes = 0;

    bool operator==(const PackageHeader& other) const = default;
};

class PackageHeaderBuilder {
public:
    PackageHeaderBuilder(u64 fileBytes, u64 mostFileBytes) noexcept;

    std::optional<PackageRefusal> build(const CheckedBytesProxy& window,
                                        PackageHeader& header) const;

private:
    u64 m_fileBytes;
    u64 m_mostFileBytes;
};

} // namespace gdl
