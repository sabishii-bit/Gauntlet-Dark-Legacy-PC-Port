#pragma once

#include <array>
#include <span>
#include <string>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::test {

struct PlainIdentity {
    std::vector<std::array<u8, 32>> chunkHashes;
    std::array<u8, 32> id{};
};

class PlainIdentityBuilder {
public:
    explicit PlainIdentityBuilder(std::span<const u8> package) : m_package(package) {}

    PlainIdentity build() const;
    static std::string hexText(const std::array<u8, 32>& hash);

private:
    std::span<const u8> m_package;
};

} // namespace gdl::test
