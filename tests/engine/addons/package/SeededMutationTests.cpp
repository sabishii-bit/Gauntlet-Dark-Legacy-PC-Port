#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptancePins.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/MutationBaseFactory.h"
#include "engine/addons/package/MutationOracleChain.h"
#include "engine/addons/package/PackageMutantIterator.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::AcceptancePins;
using test::MutantSeries;
using test::PackageMutantIterator;

namespace {

constexpr u32 kSeeds = 8;
constexpr u32 kMutantsOfAShortBase = 2'000;
constexpr u32 kMutantsOfTheLongBase = 24;
constexpr u32 kShareOfTheLongBase = 8;
constexpr usize kMostTold = 10;

struct MutationRun {
    u32 mutants = kMutantsOfAShortBase;
    u32 longMutants = kMutantsOfTheLongBase;
    u32 ownSeed = 0;
    bool pinned = true;

    bool operator==(const MutationRun& other) const = default;
};

struct NumberedBase {
    u32 number = 0;
    const test::HostilePackage& package;
    u32 mutants = 0;
};

std::vector<std::string> none() {
    return {};
}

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

MutationRun runAskedFor(const char* mutants, const char* seed) {
    MutationRun run;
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

MutationRun runOfThisProcess() {
    return runAskedFor(std::getenv("GDL_ADDON_MUTANTS"), std::getenv("GDL_ADDON_SEED"));
}

void checkMutants(const NumberedBase& base, const MutationRun& run) {
    const test::MutationOracleChain oracle(test::GameTablesFactory::create(), base.package.bytes);
    CHECK(oracle.judge(base.package.bytes).accepted);
    std::array<u32, kSeeds> accepted{};
    std::vector<std::string> told;
    usize faulty = 0;
    for (u32 seed = 1; seed <= kSeeds; ++seed) {
        PackageMutantIterator mutants(base.package, MutantSeries{.seed = seed,
                                                                 .base = base.number,
                                                                 .mutants = base.mutants,
                                                                 .ownSeed = run.ownSeed});
        while (mutants.hasNext()) {
            const test::PackageMutant mutant = mutants.next();
            const test::MutantVerdict verdict = oracle.judge(mutant.bytes);
            accepted.at(seed - 1) += verdict.accepted ? 1U : 0U;
            faulty += verdict.faults.empty() ? 0U : 1U;
            if (!verdict.faults.empty() && told.size() < kMostTold) {
                told.push_back(std::format("seed {}, mutant {}, base {}, own seed {}, {}: {}", seed,
                                           mutant.number, base.number, run.ownSeed, mutant.mutation,
                                           verdict.faults.front()));
            }
        }
    }
    CHECK(told == none());
    CHECK(faulty == 0);
    if (run.pinned) {
        CHECK(accepted == AcceptancePins::kAcceptedMutants.at(base.number));
    }
}

} // namespace

TEST_CASE("each mutant of the smallest package is refused with a code or accepted soundly",
          "[addons][package][mutation]") {
    const test::HostilePackage package = test::MutationBaseFactory::smallest();
    const MutationRun run = runOfThisProcess();
    checkMutants({.number = 0, .package = package, .mutants = run.mutants}, run);
}

TEST_CASE("each mutant of a package of every kind is refused with a code or accepted soundly",
          "[addons][package][mutation]") {
    const test::HostilePackage package = test::MutationBaseFactory::everyKind();
    const MutationRun run = runOfThisProcess();
    checkMutants({.number = 1, .package = package, .mutants = run.mutants}, run);
}

TEST_CASE("each mutant of a package of two definitions is refused with a code or accepted soundly",
          "[addons][package][mutation]") {
    const test::HostilePackage package = test::MutationBaseFactory::twoDefinitions();
    const MutationRun run = runOfThisProcess();
    checkMutants({.number = 2, .package = package, .mutants = run.mutants}, run);
}

TEST_CASE("each mutant of a package longer than two windows is refused or accepted soundly",
          "[addons][package][mutation]") {
    const test::HostilePackage package = test::MutationBaseFactory::longDefinitions();
    const MutationRun run = runOfThisProcess();
    checkMutants({.number = 3, .package = package, .mutants = run.longMutants}, run);
}

TEST_CASE("a run takes its number of mutants and its own seed only from sound whole numbers",
          "[addons][package][mutation]") {
    const MutationRun plain;
    CHECK(plain == MutationRun{.mutants = 2'000, .longMutants = 24, .ownSeed = 0, .pinned = true});
    CHECK(runAskedFor(nullptr, nullptr) == plain);
    CHECK(runAskedFor("16777216", nullptr) ==
          MutationRun{.mutants = 16'777'216, .longMutants = 2'097'152, .pinned = false});
    CHECK(runAskedFor("7", nullptr) ==
          MutationRun{.mutants = 7, .longMutants = 1, .pinned = false});
    CHECK(runAskedFor(nullptr, "4294967295") ==
          MutationRun{.ownSeed = 4'294'967'295, .pinned = false});
    CHECK(runAskedFor("800", "7") ==
          MutationRun{.mutants = 800, .longMutants = 100, .ownSeed = 7, .pinned = false});
    for (const char* bad : {"", "0", "-1", "+1", " 1", "1 ", "1e3", "0x10", "many", "4294967296"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(runAskedFor(bad, nullptr), std::invalid_argument);
        CHECK_THROWS_AS(runAskedFor(nullptr, bad), std::invalid_argument);
    }
    CHECK_THROWS_AS(runAskedFor("16777217", nullptr), std::invalid_argument);
}
