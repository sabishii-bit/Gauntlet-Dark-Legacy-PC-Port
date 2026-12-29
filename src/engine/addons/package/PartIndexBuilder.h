#pragma once

#include <optional>

#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

class PartIndexBuilder {
public:
    PartIndexBuilder(u64 fileBytes, const PackageHeader& header) noexcept;

    std::optional<PackageRefusal> build(const CheckedBytesProxy& window,
                                        PackagePartTable& table) const;

private:
    std::optional<PackageRefusal> lengthFault(u64 bodiesEnd) const;

    u64 m_fileBytes;
    PackageHeader m_header;
};

} // namespace gdl
