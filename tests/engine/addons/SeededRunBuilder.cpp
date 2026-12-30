#include "engine/addons/SeededRunBuilder.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <string_view>

#include "engine/addons/package/PackageMutantIterator.h"

namespace gdl::test {

namespace {

constexpr u32 kShareOfTheLongBase = 8;

u32 wholeNumber(std::string_view variable, std::string_view text, u32 most) {
    u32 number = 0;
    const char* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, number);
    if (error != std::errc{} || stop != end || number == 0 || number > most) {
        throw std::invalid_argument(
            std::format("{} needs a whole number from 1 to {}, not '{}'", variable, most, text));
    }
    return number;
}

} // namespace

SeededRun SeededRunBuilder::build(const char* mutants, const char* seed) {
    SeededRun run;
    if (mutants != nullptr) {
        run.mutants =
            wholeNumber("GDL_ADDON_MUTANTS", mutants, PackageMutantIterator::kMostMutants);
        run.longMutants = std::max(run.mutants / kShareOfTheLongBase, 1U);
        run.pinned = false;
    }
    if (seed != nullptr) {
        run.ownSeed = wholeNumber("GDL_ADDON_SEED", seed, 0xFFFF'FFFFU);
        run.pinned = false;
    }
    return run;
}

SeededRun SeededRunBuilder::ofThisProcess() {
    return build(std::getenv("GDL_ADDON_MUTANTS"), std::getenv("GDL_ADDON_SEED"));
}

} // namespace gdl::test
