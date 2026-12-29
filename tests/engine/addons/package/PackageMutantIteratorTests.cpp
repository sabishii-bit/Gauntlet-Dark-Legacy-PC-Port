#include <set>
#include <stdexcept>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/MutationBaseFactory.h"
#include "engine/addons/package/PackageMutantIterator.h"
#include "engine/addons/package/PackageMutationStrategy.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::HostilePackage;
using test::MutantSeries;
using test::PackageMutant;
using test::PackageMutantIterator;

namespace {

constexpr u32 kMutants = 2'000;
constexpr u32 kSeeds = 8;
constexpr u32 kBases = 4;

std::set<u32> diceSeedsOfARun(u32 ownSeed) {
    std::set<u32> seeds;
    for (u32 seed = 1; seed <= kSeeds; ++seed) {
        for (u32 base = 0; base < kBases; ++base) {
            const MutantSeries series{.seed = seed, .base = base, .ownSeed = ownSeed};
            for (u32 number = 0; number < kMutants; ++number) {
                seeds.insert(PackageMutantIterator::diceSeed(series, number));
            }
        }
    }
    return seeds;
}

} // namespace

TEST_CASE("a series gives its mutants in order and any of them alone",
          "[addons][package][mutation]") {
    const HostilePackage base = test::MutationBaseFactory::twoDefinitions();
    const std::vector<u8> untouched = base.bytes;
    PackageMutantIterator mutants(base, {.seed = 3, .base = 2, .mutants = 40});
    std::set<std::vector<u8>> seen;
    u32 number = 0;
    while (mutants.hasNext()) {
        const PackageMutant mutant = mutants.next();
        CHECK(mutant.number == number);
        const PackageMutant alone =
            PackageMutantIterator(base, {.seed = 3, .base = 2, .mutants = 1}).mutantOf(number);
        CHECK(alone.bytes == mutant.bytes);
        CHECK(alone.mutation == mutant.mutation);
        seen.insert(mutant.bytes);
        ++number;
    }
    CHECK(number == 40);
    CHECK(seen.size() > 35);
    CHECK(base.bytes == untouched);
    CHECK_THROWS_AS(mutants.next(), std::out_of_range);
}

TEST_CASE("a mutant is the change that its dice pick", "[addons][package][mutation]") {
    const HostilePackage base = test::MutationBaseFactory::twoDefinitions();
    const MutantSeries series{.seed = 5, .base = 2, .mutants = 20};
    const PackageMutantIterator mutants(base, series);
    for (u32 number = 0; number < series.mutants; ++number) {
        CAPTURE(number);
        test::MutationDice dice(PackageMutantIterator::diceSeed(series, number));
        const auto& mutation = test::PackageMutationStrategy::pickedFor(base, dice);
        HostilePackage package = base;
        mutation.change(package, dice);
        CHECK(mutants.mutantOf(number).mutation == mutation.name);
        CHECK(mutants.mutantOf(number).bytes == package.bytes);
    }
}

TEST_CASE("seed, base and number of a mutant stand in one value", "[addons][package][mutation]") {
    CHECK(PackageMutantIterator::diceSeed({.seed = 1}, 0) == 0x1000'0000);
    CHECK(PackageMutantIterator::diceSeed({.seed = 8, .base = 3}, 1'999) == 0x8300'07CF);
    CHECK(diceSeedsOfARun(0).size() == usize{kSeeds} * kBases * kMutants);
}

TEST_CASE("an own seed gives a run mutants that the plain run does not have",
          "[addons][package][mutation]") {
    CHECK(PackageMutantIterator::diceSeed({.seed = 1, .ownSeed = 1}, 0) == 0x8E37'79B9);
    const std::set<u32> plain = diceSeedsOfARun(0);
    for (const u32 ownSeed : {1U, 2U, 20'261'228U}) {
        CAPTURE(ownSeed);
        const std::set<u32> own = diceSeedsOfARun(ownSeed);
        CHECK(own.size() == plain.size());
        usize shared = 0;
        for (const u32 seed : own) {
            shared += plain.contains(seed) ? 1U : 0U;
        }
        CHECK(shared == 0);
    }
}

TEST_CASE("a series that does not fit its value is refused", "[addons][package][mutation]") {
    const HostilePackage base = test::MutationBaseFactory::smallest();
    CHECK(PackageMutantIterator(base, {.seed = 15, .base = 15, .mutants = 16'777'216}).hasNext());
    CHECK_FALSE(PackageMutantIterator(base, {.mutants = 0}).hasNext());
    CHECK_THROWS_AS(PackageMutantIterator(base, {.seed = 16}), std::out_of_range);
    CHECK_THROWS_AS(PackageMutantIterator(base, {.base = 16}), std::out_of_range);
    CHECK_THROWS_AS(PackageMutantIterator(base, {.mutants = 16'777'217}), std::out_of_range);
}
