#pragma once

#include <array>
#include <span>

#include "engine/core/Types.h"
#include "engine/io/Sha256.h"

namespace gdl {

class Sha256Adapter {
public:
    void update(std::span<const u8> bytes);
    std::array<u8, 32> finish() const;

private:
    Sha256 m_hash;
};

} // namespace gdl
