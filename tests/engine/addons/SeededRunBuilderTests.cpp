#include <cstdlib>
#include <stdexcept>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/SeededRunBuilder.h"

using namespace gdl;
using test::SeededRun;
using test::SeededRunBuilder;

TEST_CASE("the numbers of a run of mutants are read from the environment", "[addons][mutation]") {
    const SeededRun plain;
    CHECK(plain == SeededRun{.mutants = 2'000, .longMutants = 24, .ownSeed = 0, .pinned = true});
    CHECK(SeededRun::kSeeds == 8);
    CHECK(SeededRunBuilder::build(nullptr, nullptr) == plain);
    CHECK(SeededRunBuilder::build("16777216", nullptr) ==
          SeededRun{.mutants = 16'777'216, .longMutants = 2'097'152, .pinned = false});
    CHECK(SeededRunBuilder::build("7", nullptr) ==
          SeededRun{.mutants = 7, .longMutants = 1, .pinned = false});
    CHECK(SeededRunBuilder::build(nullptr, "4294967295") ==
          SeededRun{.ownSeed = 4'294'967'295, .pinned = false});
    CHECK(SeededRunBuilder::build("800", "7") ==
          SeededRun{.mutants = 800, .longMutants = 100, .ownSeed = 7, .pinned = false});
    CHECK(SeededRunBuilder::ofThisProcess() ==
          SeededRunBuilder::build(std::getenv("GDL_ADDON_MUTANTS"), std::getenv("GDL_ADDON_SEED")));
}

TEST_CASE("a run takes its number of mutants and its own seed only from sound whole numbers",
          "[addons][mutation]") {
    for (const char* bad : {"", "0", "-1", "+1", " 1", "1 ", "1e3", "0x10", "many", "4294967296"}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(SeededRunBuilder::build(bad, nullptr), std::invalid_argument);
        CHECK_THROWS_AS(SeededRunBuilder::build(nullptr, bad), std::invalid_argument);
    }
    CHECK_THROWS_AS(SeededRunBuilder::build("16777217", nullptr), std::invalid_argument);
}
