#pragma once

#include <string_view>
#include <vector>

#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct MutantSeries {
    u32 seed = 1;
    u32 base = 0;
    u32 mutants = 0;
    u32 ownSeed = 0;
};

struct PackageMutant {
    u32 number = 0;
    std::string_view mutation;
    std::vector<u8> bytes;
};

class PackageMutantIterator {
public:
    static constexpr u32 kMostMutants = 1U << 24U;

    PackageMutantIterator(const HostilePackage& base, const MutantSeries& series);
    PackageMutantIterator(HostilePackage&&, const MutantSeries&) = delete;

    bool hasNext() const noexcept;
    PackageMutant next();
    PackageMutant mutantOf(u32 number) const;

    static u32 diceSeed(const MutantSeries& series, u32 number) noexcept;

private:
    const HostilePackage& m_base;
    MutantSeries m_series;
    u32 m_next = 0;
};

} // namespace gdl::test
