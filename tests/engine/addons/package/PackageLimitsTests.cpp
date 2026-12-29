#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Limit = std::pair<std::string_view, u64>;

constexpr std::array kExpected{
    Limit{"header-bytes", 16},
    Limit{"least-header-prefix-bytes", 10},
    Limit{"least-package-bytes", 31},
    Limit{"most-imported-bytes", 268'435'456},
    Limit{"most-parts", 256},
    Limit{"longest-part-name", 64},
    Limit{"longest-part-suffix", 8},
    Limit{"least-index-bytes", 15},
    Limit{"most-index-bytes", 17'610},
    Limit{"chunk-bytes", 65'536},
    Limit{"hash-bytes", 32},
    Limit{"most-chunks", 4'096},
    Limit{"format-number", 1},
    Limit{"intake-revision", 1},
    Limit{"most-manifest-bytes", 32'768},
    Limit{"most-manifest-source-bytes", 131'072},
    Limit{"most-definition-bytes", 1'048'576},
    Limit{"most-definition-source-bytes", 4'194'304},
    Limit{"deepest-json", 8},
    Limit{"longest-json-string", 255},
    Limit{"most-integer-digits", 10},
    Limit{"most-fraction-digits", 4},
    Limit{"decimal-scale", 10'000},
    Limit{"shortest-addon-id", 3},
    Limit{"longest-addon-id", 32},
    Limit{"longest-name", 32},
    Limit{"longest-title", 48},
    Limit{"longest-author", 48},
    Limit{"longest-summary", 160},
    Limit{"longest-license", 32},
    Limit{"longest-label", 48},
    Limit{"most-modules", 16},
    Limit{"most-provided-entries", 64},
    Limit{"most-palette-entries", 64},
    Limit{"most-settings", 16},
    Limit{"most-room-settings", 8},
    Limit{"fewest-choices", 2},
    Limit{"most-choices", 16},
    Limit{"longest-level-name", 16},
    Limit{"longest-reference-scope", 48},
    Limit{"most-scope-segments", 4},
    Limit{"longest-reference-object", 32},
    Limit{"most-quoted-characters", 32},
    Limit{"most-nearest-candidates", 64},
    Limit{"longest-nearest-candidate", 32},
    Limit{"farthest-nearest-word", 2},
    Limit{"most-findings", 100},
    Limit{"most-folder-entries", 4'096},
};

} // namespace

TEST_CASE("each limit of an add-on package has the value that the format gives it",
          "[addons][package]") {
    REQUIRE(kNamedLimits.size() == kExpected.size());
    for (usize row = 0; row < kExpected.size(); ++row) {
        CAPTURE(kExpected.at(row).first);
        CHECK(kNamedLimits.at(row).name == kExpected.at(row).first);
        CHECK(kNamedLimits.at(row).value == kExpected.at(row).second);
    }
}

TEST_CASE("no two limits of an add-on package share a name", "[addons][package]") {
    for (const NamedLimit& limit : kNamedLimits) {
        CAPTURE(limit.name);
        CHECK(std::ranges::count(kNamedLimits, limit.name, &NamedLimit::name) == 1);
    }
}
