#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "TestSupport.h"
#include "game/characters/ClassData.h"
#include "game/rollback/LoadTimingCommand.h"

namespace {
using namespace gdl;

TEST_CASE("the figure load probe records each class and color headlessly",
          "[assets][load-timing]") {
    const auto root = test::assetOrSkip("POWERUPS/objects.ngc").parent_path().parent_path();
    const auto samples = test::LoadTimingCommand::measure(root);
    REQUIRE(samples.size() == game::kClassCount * game::kColorCount * 2);
    CHECK(std::ranges::any_of(
        samples, [](const auto& sample) { return sample.loaded && sample.bytes > 0; }));
}
}
