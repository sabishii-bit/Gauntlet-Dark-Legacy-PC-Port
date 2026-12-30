#include <array>
#include <format>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/SeededRunBuilder.h"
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
using test::SeededRun;
using test::SeededRunBuilder;

namespace {

constexpr usize kMostTold = 10;

struct NumberedBase {
    u32 number = 0;
    const test::HostilePackage& package;
    u32 mutants = 0;
};

std::vector<std::string> none() {
    return {};
}

void checkMutants(const NumberedBase& base, const SeededRun& run) {
    const test::MutationOracleChain oracle(test::GameTablesFactory::create(), base.package.bytes);
    CHECK(oracle.judge(base.package.bytes).accepted);
    std::array<u32, SeededRun::kSeeds> accepted{};
    std::vector<std::string> told;
    usize faulty = 0;
    for (u32 seed = 1; seed <= SeededRun::kSeeds; ++seed) {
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
    const SeededRun run = SeededRunBuilder::ofThisProcess();
    checkMutants({.number = 0, .package = package, .mutants = run.mutants}, run);
}

TEST_CASE("each mutant of a package of every kind is refused with a code or accepted soundly",
          "[addons][package][mutation]") {
    const test::HostilePackage package = test::MutationBaseFactory::everyKind();
    const SeededRun run = SeededRunBuilder::ofThisProcess();
    checkMutants({.number = 1, .package = package, .mutants = run.mutants}, run);
}

TEST_CASE("each mutant of a package of two definitions is refused with a code or accepted soundly",
          "[addons][package][mutation]") {
    const test::HostilePackage package = test::MutationBaseFactory::twoDefinitions();
    const SeededRun run = SeededRunBuilder::ofThisProcess();
    checkMutants({.number = 2, .package = package, .mutants = run.mutants}, run);
}

TEST_CASE("each mutant of a package longer than two windows is refused or accepted soundly",
          "[addons][package][mutation]") {
    const test::HostilePackage package = test::MutationBaseFactory::longDefinitions();
    const SeededRun run = SeededRunBuilder::ofThisProcess();
    checkMutants({.number = 3, .package = package, .mutants = run.longMutants}, run);
}
