#include <algorithm>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbFlyweight.h"
#include "game/app/CommandLine.h"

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
        {AddonVerb::Check, "--addon-check", {Path}, None, "accepted"},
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

std::vector<std::string> optionsOfTheUsageText() {
    std::vector<std::string> names;
    std::istringstream lines{usageText()};
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with("  --")) {
            names.push_back(line.substr(2, line.find(' ', 2) - 2));
        }
    }
    return names;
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
        CHECK(found->successCode == (row.successResult == "accepted"
                                         ? std::optional{AddonCode::CheckAccepted}
                                         : std::nullopt));
    }
}

TEST_CASE("a word that only looks like an add-on verb is none", "[game][addons][verbs]") {
    for (const std::string_view word :
         {"--addon-chek", "--addon-checks", "--addon-", "addon-check", "--Addon-check", "",
          "--addon-keep", "--addon-clean", "--addon-store", "--addon-helper", "--addon-new",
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
    CHECK_FALSE(report->onlyVerb.has_value());

    const AddonOptionRow* depth = AddonVerbFlyweight::optionNamed("--depth");
    REQUIRE(depth != nullptr);
    CHECK(depth->option == AddonOption::Depth);
    CHECK(depth->value == AddonWordKind::CheckDepth);
    CHECK(depth->onlyVerb == AddonVerb::Check);

    const AddonOptionRow* setting = AddonVerbFlyweight::optionNamed("--setting");
    REQUIRE(setting != nullptr);
    CHECK(setting->option == AddonOption::Setting);
    CHECK(setting->value == AddonWordKind::SettingAssignment);
    CHECK(setting->onlyVerb == AddonVerb::Run);
}

TEST_CASE("the game reads each option that a run hands on, with a value where the table wants one",
          "[game][addons][verbs]") {
    usize handedOn = 0;
    for (const AddonOptionRow& row : AddonVerbFlyweight::options()) {
        if (row.option != AddonOption::Game) {
            continue;
        }
        ++handedOn;
        CAPTURE(row.name);
        CHECK(row.onlyVerb == AddonVerb::Run);
        const std::vector<std::string_view> alone{row.name};
        const std::vector<std::string_view> withValue{row.name, "3"};
        const bool takesValue = row.value.has_value();
        CHECK((parseCommandLine(alone, {}).action == CommandLineAction::Fail) == takesValue);
        CHECK((parseCommandLine(withValue, {}).action == CommandLineAction::Run) == takesValue);
    }
    CHECK(handedOn == 11);
}

TEST_CASE("a run hands on every option of the usage text but those of online play and of help",
          "[game][addons][verbs]") {
    const auto names = optionsOfTheUsageText();
    REQUIRE(names.size() > 11);
    for (const std::string& name : names) {
        CAPTURE(name);
        const bool known = AddonVerbFlyweight::verbNamed(name) != nullptr ||
                           AddonVerbFlyweight::optionNamed(name) != nullptr;
        const bool leftOut =
            name.starts_with("--netplay-") || name == "--help" || name == "--version";
        CHECK(known != leftOut);
    }
}

TEST_CASE("the usage text names the verbs that work and their options, each once",
          "[game][addons][verbs]") {
    auto names = optionsOfTheUsageText();
    std::erase_if(names, [](const std::string& name) {
        const AddonOptionRow* option = AddonVerbFlyweight::optionNamed(name);
        return AddonVerbFlyweight::verbNamed(name) == nullptr &&
               (option == nullptr || option->option == AddonOption::Game);
    });
    CHECK(names == std::vector<std::string>{"--addon-check", "--addon-pack", "--addon-run",
                                            "--setting", "--depth", "--report"});
}

} // namespace
