#include <filesystem>
#include <optional>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using Fault = std::optional<AddonCode>;

constexpr Fault kTooLong = AddonCode::StorePathTooLong;

usize unitsOf(const std::filesystem::path& path) {
    return path.u16string().size();
}

std::filesystem::path rootOfTheVolume() {
    return std::filesystem::current_path().root_path();
}

std::filesystem::path pathOf(usize units) {
    const std::filesystem::path volume = rootOfTheVolume();
    return volume / std::string(units - unitsOf(volume), 'a');
}

Fault rootFault(const std::filesystem::path& root) {
    return StorePathRuleChain::rootFault(root, PathMeasure::WholePath);
}

Fault targetFault(const std::filesystem::path& target) {
    return StorePathRuleChain::exportTargetFault(target, PathMeasure::WholePath);
}

} // namespace

TEST_CASE("a root is as long as the longest path below it allows and no longer",
          "[addons][store]") {
    CHECK(rootFault(pathOf(187)) == std::nullopt);
    CHECK(rootFault(pathOf(195)) == std::nullopt);
    CHECK(rootFault(pathOf(196)) == kTooLong);
    CHECK(rootFault(pathOf(4'000)) == kTooLong);
}

TEST_CASE("a separator at the end of a root does not count", "[addons][store]") {
    CHECK(rootFault(pathOf(195) / "") == std::nullopt);
    CHECK(rootFault(pathOf(196) / "") == kTooLong);
    CHECK(rootFault(rootOfTheVolume()) == std::nullopt);
}

TEST_CASE("a root is measured from its volume and not as it was written", "[addons][store]") {
    const usize outer = unitsOf(std::filesystem::current_path() / "");
    REQUIRE(outer < 195);
    CHECK(rootFault(std::string(195 - outer, 'a')) == std::nullopt);
    CHECK(rootFault(std::string(196 - outer, 'a')) == kTooLong);
}

TEST_CASE("a root is measured in the units of UTF-16", "[addons][store]") {
    const std::filesystem::path accent(u8"\u00E9");
    const std::filesystem::path pair(u8"\U0001F600");
    const auto ending = [](usize units, const std::filesystem::path& last) {
        std::filesystem::path path = pathOf(units);
        path += last;
        return path;
    };
    CHECK(rootFault(ending(194, accent)) == std::nullopt);
    CHECK(rootFault(ending(195, accent)) == kTooLong);
    CHECK(rootFault(ending(193, pair)) == std::nullopt);
    CHECK(rootFault(ending(194, pair)) == kTooLong);
}

TEST_CASE("the target of an export leaves room for its part file", "[addons][store]") {
    CHECK(targetFault(pathOf(254)) == std::nullopt);
    CHECK(targetFault(pathOf(255)) == kTooLong);
    const usize outer = unitsOf(std::filesystem::current_path() / "");
    REQUIRE(outer < 254);
    CHECK(targetFault(std::string(254 - outer, 'a')) == std::nullopt);
    CHECK(targetFault(std::string(255 - outer, 'a')) == kTooLong);
}

TEST_CASE("where only a file's name has a bound, a root has none and a target its name's bytes",
          "[addons][store]") {
    const auto target = [](const std::filesystem::path& name) {
        return StorePathRuleChain::exportTargetFault(pathOf(400) / name, PathMeasure::FileName);
    };
    CHECK(StorePathRuleChain::rootFault(pathOf(4'000), PathMeasure::FileName) == std::nullopt);
    CHECK(target(std::string(250, 'a')) == std::nullopt);
    CHECK(target(std::string(251, 'a')) == kTooLong);
    CHECK(target(std::u8string(248, u8'a') + u8"\u00E9") == std::nullopt);
    CHECK(target(std::u8string(249, u8'a') + u8"\u00E9") == kTooLong);
}

TEST_CASE("a path is measured as this system bounds it", "[addons][store]") {
#ifdef _WIN32
    CHECK(StorePathRuleChain::rootFault(pathOf(196)) == kTooLong);
    CHECK(StorePathRuleChain::exportTargetFault(pathOf(255)) == kTooLong);
#else
    CHECK(StorePathRuleChain::rootFault(pathOf(196)) == std::nullopt);
    CHECK(StorePathRuleChain::exportTargetFault(pathOf(255)) == kTooLong);
    CHECK(StorePathRuleChain::exportTargetFault(pathOf(400) / "a.gwad") == std::nullopt);
#endif
}
