#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"

#include "game/addons/AddonVerbFlyweight.h"

namespace {

using namespace gdl;
using namespace gdl::game;

struct ExpectedVerb {
    AddonVerb verb;
    std::string_view name;
    std::vector<AddonWordKind> arguments;
    AddonStoreUse store;
    std::string_view successResult;
};

std::vector<ExpectedVerb> expectedVerbs() {
    using enum AddonWordKind;
    using enum AddonStoreUse;
    return {
        {AddonVerb::Check, "--addon-check", {Path}, Read, "accepted"},
        {AddonVerb::Pack, "--addon-pack", {Path, Path}, None, "accepted"},
        {AddonVerb::Run, "--addon-run", {Path}, Mount, "accepted"},
        {AddonVerb::Install, "--addon-install", {Path}, Write, "done"},
        {AddonVerb::Remove, "--addon-remove", {PackageId}, Write, "done"},
        {AddonVerb::Enable, "--addon-enable", {PackageId}, Write, "done"},
        {AddonVerb::Disable, "--addon-disable", {PackageId}, Write, "done"},
        {AddonVerb::Export, "--addon-export", {PackageId, Path}, Read, "done"},
        {AddonVerb::List, "--addon-list", {}, Read, "done"},
        {AddonVerb::Set,
         "--addon-set",
         {PackageOrAddonId, SettingName, SettingValue},
         Write,
         "done"},
        {AddonVerb::Order, "--addon-order", {PackageOrAddonId, OrderPlace}, Write, "done"},
    };
}

TEST_CASE("the table holds the eleven add-on verbs and each is found by its name",
          "[game][addons][verbs]") {
    const auto expected = expectedVerbs();
    REQUIRE(AddonVerbFlyweight::verbs().size() == expected.size());
    for (const ExpectedVerb& row : expected) {
        CAPTURE(row.name);
        const AddonVerbRow* found = AddonVerbFlyweight::verbNamed(row.name);
        REQUIRE(found != nullptr);
        CHECK(found == &AddonVerbFlyweight::verb(row.verb));
        CHECK(found->verb == row.verb);
        CHECK(std::ranges::equal(found->arguments, row.arguments));
        CHECK(found->store == row.store);
        CHECK(found->successResult == row.successResult);
        CHECK(found->successCode ==
              (row.successResult == "accepted" ? AddonCode::CheckAccepted : AddonCode::StoreDone));
    }
}

TEST_CASE("a word that only looks like an add-on verb is none", "[game][addons][verbs]") {
    for (const std::string_view word :
         {"--addon-chek", "--addon-checks", "--addon-", "addon-check", "--Addon-check", "",
          "--addon-keep", "--addon-clean", "--addon-stores", "--addon-helper", "--addon-new",
          "--addon-setup", "--addon-names", "--addon-scripts", "--show-addons"}) {
        CAPTURE(word);
        CHECK(AddonVerbFlyweight::verbNamed(word) == nullptr);
        CHECK(AddonVerbFlyweight::optionNamed(word) == nullptr);
    }
}

TEST_CASE("the report is an option of every verb and the depth and the settings of one",
          "[game][addons][verbs]") {
    const AddonOptionRow* report = AddonVerbFlyweight::optionNamed("--report");
    REQUIRE(report != nullptr);
    CHECK(report->option == AddonOption::Report);
    CHECK(report->value == AddonWordKind::Path);
    CHECK(std::ranges::equal(report->verbs, AddonVerbFlyweight::verbs(), {}, {},
                             &AddonVerbRow::verb));

    const AddonOptionRow* depth = AddonVerbFlyweight::optionNamed("--depth");
    REQUIRE(depth != nullptr);
    CHECK(depth->option == AddonOption::Depth);
    CHECK(depth->value == AddonWordKind::CheckDepth);
    CHECK(std::ranges::equal(depth->verbs, std::array{AddonVerb::Check}));

    const AddonOptionRow* setting = AddonVerbFlyweight::optionNamed("--setting");
    REQUIRE(setting != nullptr);
    CHECK(setting->option == AddonOption::Setting);
    CHECK(setting->value == AddonWordKind::SettingAssignment);
    CHECK(std::ranges::equal(setting->verbs, std::array{AddonVerb::Run}));
}

TEST_CASE("a store may be named beside a check and beside each verb of the store",
          "[game][addons][verbs]") {
    const AddonOptionRow* store = AddonVerbFlyweight::optionNamed("--addon-store");
    REQUIRE(store != nullptr);
    CHECK(store->option == AddonOption::Store);
    CHECK(store->value == AddonWordKind::Path);
    CHECK(std::ranges::equal(store->verbs,
                             std::array{AddonVerb::Check, AddonVerb::Install, AddonVerb::Remove,
                                        AddonVerb::Enable, AddonVerb::Disable, AddonVerb::Export,
                                        AddonVerb::List, AddonVerb::Set, AddonVerb::Order}));
    CHECK(AddonVerbFlyweight::verbNamed("--addon-store") == nullptr);
}

} // namespace
