#pragma once

#include <optional>
#include <span>

#include "engine/core/Types.h"

namespace gdl {

struct SourceByteCount {
    u64 bytes = 0;
    std::optional<s32> systemError = std::nullopt;

    bool operator==(const SourceByteCount& other) const = default;
};

class PackageSource {
public:
    virtual ~PackageSource() = default;

    virtual SourceByteCount fileBytes() = 0;
    virtual SourceByteCount read(std::span<u8> window) = 0;
};

} // namespace gdl
