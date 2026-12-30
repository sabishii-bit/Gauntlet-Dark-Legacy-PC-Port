#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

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
    Limit{"shortest-entry-name", 1},
    Limit{"longest-entry-name", 32},
    Limit{"most-preset-fields", 12},
    Limit{"longest-preset-word", 32},
    Limit{"least-package-bytes", 1},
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

constexpr std::array<std::string_view, 4> kTextsOfAnEntry{"longest-title", "longest-author",
                                                          "longest-summary", "longest-license"};

std::vector<NamedLimit> boundsOfTheStore() {
    std::vector<NamedLimit> bounds(kNamedStoreLimits.begin(), kNamedStoreLimits.end());
    std::ranges::copy_if(kNamedLimits, std::back_inserter(bounds), [](const NamedLimit& limit) {
        return std::ranges::contains(kTextsOfAnEntry, limit.name);
    });
    return bounds;
}

std::string listOf(std::vector<NamedLimit> bounds) {
    std::ranges::sort(bounds, {}, &NamedLimit::name);
    std::string lines;
    for (const NamedLimit& bound : bounds) {
        lines += std::format(R"({}{{"name":"{}","value":{}}})", lines.empty() ? "" : ",\n",
                             bound.name, bound.value);
    }
    return "{\"format\":1,\n\"bounds\":[\n" + lines + "\n]}\n";
}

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

TEST_CASE("the launcher's list of the store's bounds is the game's table", "[addons][store]") {
    const std::vector<NamedLimit> bounds = boundsOfTheStore();
    CHECK(bounds.size() == kNamedStoreLimits.size() + kTextsOfAnEntry.size());
    CHECK(readTextFile(std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / "store-bounds.json") ==
          listOf(bounds));
}

TEST_CASE("the list of bounds has one line a bound, sorted, with its value", "[addons][store]") {
    CHECK(listOf({{.name = "most", .value = 268'435'456}, {.name = "least", .value = 1}}) ==
          "{\"format\":1,\n"
          "\"bounds\":[\n"
          "{\"name\":\"least\",\"value\":1},\n"
          "{\"name\":\"most\",\"value\":268435456}\n"
          "]}\n");
}
