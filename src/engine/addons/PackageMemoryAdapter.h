#pragma once

#include <span>
#include <vector>

#include "engine/addons/package/PackageSource.h"
#include "engine/core/Types.h"

namespace gdl {

class PackageMemoryAdapter final : public PackageSource {
public:
    explicit PackageMemoryAdapter(std::span<const u8> image) noexcept;
    explicit PackageMemoryAdapter(std::vector<u8>&&) = delete;

    SourceByteCount fileBytes() override;
    SourceByteCount read(std::span<u8> window) override;

private:
    std::span<const u8> m_image;
    std::span<const u8> m_unread;
};

} // namespace gdl
