#include <stdexcept>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "FileRecipeFactory.h"

using namespace gdl;
using test::FileRecipeFactory;

TEST_CASE("a recipe gives the bytes that its input names", "[game][addons][verbs]") {
    CHECK_FALSE(FileRecipeFactory::create("nothing").bytes.has_value());
    const auto walk = FileRecipeFactory::create("evening-walk-package");
    REQUIRE(walk.bytes.has_value());
    CHECK(walk.bytes->size() == 609);
    CHECK(walk.reportFolderExists);

    const auto lost =
        FileRecipeFactory::create("evening-walk-package-and-a-report-path-in-a-missing-folder");
    CHECK(lost.bytes == walk.bytes);
    CHECK_FALSE(lost.reportFolderExists);

    const auto changed = FileRecipeFactory::create("manifest-with-format-2");
    REQUIRE(changed.bytes.has_value());
    CHECK(changed.bytes->size() == walk.bytes->size());
    CHECK(changed.bytes != walk.bytes);
}

TEST_CASE("an input without a recipe is an error of the test", "[game][addons][verbs]") {
    CHECK_THROWS_AS(FileRecipeFactory::create("evening-walk"), std::invalid_argument);
}
