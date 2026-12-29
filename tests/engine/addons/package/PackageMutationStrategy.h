#pragma once

#include <span>
#include <string_view>

#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/core/Types.h"
#include "engine/math/Mt19937.h"

namespace gdl::test {

class MutationDice {
public:
    explicit MutationDice(u32 seed) noexcept : m_generator(seed) {}

    usize roll(usize sides);
    usize rollBetween(usize least, usize most);

private:
    Mt19937 m_generator;
};

enum class MutationGroup : u8 { Blind, Structural, Deep, Edge };

struct PackageMutationStrategy {
    using Change = void (*)(HostilePackage& package, MutationDice& dice);

    std::string_view name;
    MutationGroup group = MutationGroup::Blind;
    u32 weight = 0;
    usize leastParts = 1;
    Change change = nullptr;

    bool suits(const HostilePackage& package) const;

    static std::span<const PackageMutationStrategy> all();
    static const PackageMutationStrategy& named(std::string_view name);
    static const PackageMutationStrategy& pickedFor(const HostilePackage& package,
                                                    MutationDice& dice);
};

} // namespace gdl::test
