#pragma once

#include <span>
#include <string>
#include <string_view>

#include "engine/addons/package/PackageMutationStrategy.h"

namespace gdl::test {

struct LaneTailMutationStrategy {
    using Change = void (*)(std::string& line, MutationDice& dice);

    std::string_view name;
    Change change = nullptr;

    static std::span<const LaneTailMutationStrategy> all();
    static std::span<const std::string_view> boundaryNumbers();
    static const LaneTailMutationStrategy& named(std::string_view name);
    static const LaneTailMutationStrategy& picked(MutationDice& dice);
};

} // namespace gdl::test
