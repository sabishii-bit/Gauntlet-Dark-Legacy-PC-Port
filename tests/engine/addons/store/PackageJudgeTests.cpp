#include <concepts>
#include <optional>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/PackageJudge.h"

using namespace gdl;

TEST_CASE("a judge is asked with a source, a named depth and the id that is expected",
          "[addons][store]") {
    STATIC_REQUIRE(std::same_as<std::invoke_result_t<const PackageJudge&, PackageSource&,
                                                     IntakeDepth, const PackageId&>,
                                JudgedPackage>);
    STATIC_REQUIRE_FALSE(std::is_invocable_v<const PackageJudge&, PackageSource&, IntakeDepth>);
    STATIC_REQUIRE_FALSE(
        std::is_invocable_v<const PackageJudge&, PackageSource&, const PackageId&>);
    STATIC_REQUIRE_FALSE(std::is_invocable_v<const PackageJudge&, PackageSource&, IntakeDepth,
                                             const std::optional<PackageId>&>);
}

TEST_CASE("an answer without a word of the game carries no labels", "[addons][store]") {
    const JudgedPackage judged;
    CHECK_FALSE(judged.result.accepted.has_value());
    CHECK_FALSE(judged.labels.has_value());
}
