#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Limit = std::pair<std::string_view, u64>;

constexpr std::array kExpected{
    Limit{"index-schema", 1},
    Limit{"most-index-bytes", 2'097'152},
    Limit{"deepest-index-json", 16},
    Limit{"most-object-members", 1'024},
    Limit{"most-entries", 256},
    Limit{"most-entry-kinds", 64},
    Limit{"most-entry-settings", 32},
    Limit{"longest-entry-name", 32},
    Limit{"most-preset-fields", 12},
    Limit{"longest-preset-word", 32},
    Limit{"most-package-bytes", 268'435'456},
    Limit{"latest-day", 999'999},
    Limit{"longest-stored-code", 64},
    Limit{"package-name-digits", 16},
    Limit{"arrival-name-digits", 16},
    Limit{"most-arrival-draws", 5},
    Limit{"longest-stored-name", 54},
    Limit{"longest-path", 259},
    Limit{"longest-path-below-root", 64},
    Limit{"longest-root", 195},
    Limit{"longest-export-target", 254},
    Limit{"most-compared-part-bytes", 65'536},
    Limit{"longest-file-name-bytes", 255},
    Limit{"lock-tries", 5},
    Limit{"lock-pause-milliseconds", 200},
    Limit{"waiting-lock-pause-milliseconds", 1'000},
    Limit{"longest-lock-wait-milliseconds", 90'000},
    Limit{"refusal-pause-milliseconds", 200},
    Limit{"longest-refusal-wait-milliseconds", 8'000},
    Limit{"index-rereads", 5},
    Limit{"index-reread-pause-milliseconds", 200},
    Limit{"closing-publish-tries", 5},
    Limit{"closing-publish-pause-milliseconds", 200},
    Limit{"spare-bytes", 67'108'864},
    Limit{"most-counted-strangers", 4'096},
    Limit{"most-listed-findings", 8},
    Limit{"most-listed-conflicts", 8},
};

} // namespace

TEST_CASE("each limit of the add-on store has the value that the store was given",
          "[addons][store]") {
    REQUIRE(kNamedStoreLimits.size() == kExpected.size());
    for (usize row = 0; row < kExpected.size(); ++row) {
        CAPTURE(kExpected.at(row).first);
        CHECK(kNamedStoreLimits.at(row).name == kExpected.at(row).first);
        CHECK(kNamedStoreLimits.at(row).value == kExpected.at(row).second);
    }
}

TEST_CASE("no two limits of the add-on store share a name", "[addons][store]") {
    for (const NamedLimit& limit : kNamedStoreLimits) {
        CAPTURE(limit.name);
        CHECK(std::ranges::count(kNamedStoreLimits, limit.name, &NamedLimit::name) == 1);
    }
}

TEST_CASE("every code can be stored with an entry", "[addons][store]") {
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        CAPTURE(row.spelling);
        CHECK(row.spelling.size() <= StoreLimits::kLongestStoredCode);
    }
}
