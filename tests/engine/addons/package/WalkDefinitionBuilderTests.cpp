#include <stdexcept>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/WalkDefinitionBuilder.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::WalkDefinitionBuilder;

TEST_CASE("a walk is written with exactly the number of bytes that is asked for",
          "[addons][package]") {
    for (const usize bytes : {usize{4'000}, usize{65'000}, usize{65'001}, usize{1'048'576}}) {
        CAPTURE(bytes);
        const std::string walk = WalkDefinitionBuilder::ofBytes(bytes);
        CHECK(walk.size() == bytes);
        CHECK(walk.starts_with(R"({"format":1,"levels":{"base:L100":[{"id":"w)"));
        CHECK(walk.ends_with(R"(,"what":"walker","point":[0,0,0]}]}})"));
    }
    CHECK_THROWS_AS(WalkDefinitionBuilder::ofBytes(60), std::logic_error);
}
