#include <algorithm>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "AcceptedAddonAdapter.h"
#include "FolderRecipeFactory.h"
#include "RecordedVerbRun.h"
#include "SampleTextFlyweight.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/RunnableAddon.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Sample = test::SampleTextFlyweight;
using Json = nlohmann::json;
using Assignments = std::vector<AddonSettingAssignment>;
using Words = std::vector<std::string>;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kJudgedPath = "a/walk";
constexpr std::string_view kWalkPackage =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";

struct RunFolder {
    std::optional<AcceptedAddon> accepted;
    std::vector<Finding> findings;
};

std::string soundGameWords(std::span<const std::string_view> /*words*/) {
    return {};
}

void placeWalkWithEverySetting(test::HostileFolderBuilder& folder) {
    folder
        .file(Sample::kManifestName,
              Sample::changed(Sample::kWalk, R"("default":2}])",
                              R"("default":2},)"
                              R"({"name":"dark","scope":"player","type":"boolean","default":true},)"
                              R"({"name":"pace","scope":"room","type":"choice",)"
                              R"("choices":["slow","even","fast"],"default":"even"},)"
                              R"({"name":"tilt","scope":"room","type":"integer",)"
                              R"("min":-2147483648,"max":2147483647,"default":-7}])"))
        .file(Sample::kStagesName, Sample::kStages);
}

EscapedText judgedPath() {
    return FileNameTextAdapter::fromBytes(kJudgedPath);
}

RunFolder runOf(const test::HostileFolderBuilder& folder, Assignments settings = {}) {
    AddonVerbRequest request;
    request.verb = AddonVerb::Run;
    request.arguments = {paths::utf8(folder.path())};
    request.settings = std::move(settings);
    FindingListBuilder findings(judgedPath());
    AddonRunCommand run{std::string(kGameVersion), &soundGameWords};
    const auto outcome = run.perform(request, judgedPath(), findings);
    return {.accepted = test::AcceptedAddonAdapter::fromOutcome(outcome),
            .findings = findings.build()};
}

Finding valueFault(std::string_view name, AddonWord reason) {
    return {.path = judgedPath(),
            .code = AddonCode::SettingValue,
            .values = {RefusalValue::ofText(name), RefusalValue::ofWord(reason)}};
}

Finding undeclared(std::string_view name) {
    return {.path = judgedPath(),
            .code = AddonCode::SettingUndeclared,
            .values = {RefusalValue::ofText(name)}};
}

} // namespace

TEST_CASE("an accepted folder goes on as a package with its bytes, its id and its settings",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    const RunFolder run = runOf(folder, {{.name = "crowd", .value = "3"}});
    CHECK(run.findings.empty());
    REQUIRE(run.accepted.has_value());
    CHECK(run.accepted->package == kWalkPackage);
    CHECK(run.accepted->bytes == 609);
    CHECK_FALSE(run.accepted->packRevision.has_value());

    REQUIRE(run.accepted->runnable != nullptr);
    const RunnableAddon& runnable = *run.accepted->runnable;
    CHECK(runnable.settingValues == std::vector<s32>{3});
    CHECK(runnable.folderPath == judgedPath());
    REQUIRE(runnable.package != nullptr);
    CHECK(packageIdText(runnable.package->identity.id) == kWalkPackage);

    PackageMemoryAdapter image(runnable.image);
    GameIntakeFacade game(kGameVersion);
    const IntakeResult again = PackageIntakeFacade::read(
        {.source = image, .depth = IntakeDepth::Full, .tables = game.tables()});
    REQUIRE(again.accepted.has_value());
    CHECK(again.accepted->identity.id == runnable.package->identity.id);
    CHECK(again.accepted->manifest == runnable.package->manifest);
}

TEST_CASE("a folder that gives nothing but a note is accepted and goes on",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    test::FolderRecipeFactory::create("evening-walk-folder-with-a-readme", folder);
    const RunFolder run = runOf(folder);
    REQUIRE(run.findings.size() == 1);
    CHECK(run.findings.front().code == AddonCode::PackLeftOut);
    REQUIRE(run.accepted.has_value());
    CHECK(run.accepted->package == kWalkPackage);
    CHECK(run.accepted->runnable != nullptr);
}

TEST_CASE("a setting keeps its default until the command line gives it a value",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    placeWalkWithEverySetting(folder);
    struct Expected {
        Assignments given;
        std::vector<s32> values;
    };
    const std::vector<Expected> cases{
        {.given = {}, .values = {2, 1, 1, -7}},
        {.given = {{"pace", "fast"}, {"crowd", "4"}}, .values = {4, 1, 2, -7}},
        {.given = {{"dark", "false"}, {"pace", "slow"}}, .values = {2, 0, 0, -7}},
        {.given = {{"dark", "true"}, {"crowd", "1"}, {"tilt", "0"}}, .values = {1, 1, 1, 0}},
        {.given = {{"tilt", "-2147483648"}}, .values = {2, 1, 1, -2147483647 - 1}},
        {.given = {{"tilt", "2147483647"}}, .values = {2, 1, 1, 2147483647}}};
    for (const Expected& expected : cases) {
        const RunFolder run = runOf(folder, expected.given);
        CAPTURE(expected.values);
        CHECK(run.findings.empty());
        REQUIRE(run.accepted.has_value());
        REQUIRE(run.accepted->runnable != nullptr);
        CHECK(run.accepted->runnable->settingValues == expected.values);
    }
}

TEST_CASE("a value that does not fit its setting is refused with the reason",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    placeWalkWithEverySetting(folder);
    struct Expected {
        AddonSettingAssignment given;
        AddonWord reason;
    };
    const std::vector<Expected> cases{{{"dark", "1"}, AddonWord::Type},
                                      {{"dark", "True"}, AddonWord::Type},
                                      {{"dark", "yes"}, AddonWord::Type},
                                      {{"crowd", "many"}, AddonWord::Type},
                                      {{"crowd", "03"}, AddonWord::Type},
                                      {{"crowd", "+3"}, AddonWord::Type},
                                      {{"crowd", "-"}, AddonWord::Type},
                                      {{"crowd", "3 "}, AddonWord::Type},
                                      {{"crowd", "3.0"}, AddonWord::Type},
                                      {{"tilt", "-0"}, AddonWord::Type},
                                      {{"tilt", "-07"}, AddonWord::Type},
                                      {{"crowd", "0"}, AddonWord::Bounds},
                                      {{"crowd", "5"}, AddonWord::Bounds},
                                      {{"crowd", "-3"}, AddonWord::Bounds},
                                      {{"tilt", "2147483648"}, AddonWord::Bounds},
                                      {{"tilt", "-2147483649"}, AddonWord::Bounds},
                                      {{"crowd", "99999999999999999999"}, AddonWord::Bounds},
                                      {{"pace", "Slow"}, AddonWord::Choice},
                                      {{"pace", "0"}, AddonWord::Choice},
                                      {{"pace", "fas"}, AddonWord::Choice}};
    for (const Expected& expected : cases) {
        CAPTURE(expected.given.name, expected.given.value);
        const RunFolder run = runOf(folder, {expected.given});
        CHECK_FALSE(run.accepted.has_value());
        CHECK(run.findings == std::vector{valueFault(expected.given.name, expected.reason)});
    }
}

TEST_CASE("every faulty setting is told, in the order of the command line",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    placeWalkWithEverySetting(folder);
    const RunFolder run = runOf(folder, {{.name = "pace", .value = "never"},
                                         {.name = "crowed", .value = "3"},
                                         {.name = "dark", .value = "true"},
                                         {.name = "crowd", .value = "9"}});
    CHECK_FALSE(run.accepted.has_value());
    CHECK(run.findings == std::vector{valueFault("pace", AddonWord::Choice), undeclared("crowed"),
                                      valueFault("crowd", AddonWord::Bounds)});
}

TEST_CASE("the name of a setting from the command line is told escaped", "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    const RunFolder run = runOf(folder, {{.name = "a\ncrowd", .value = "3"}});
    CHECK_FALSE(run.accepted.has_value());
    CHECK(run.findings == std::vector{undeclared("a%0Acrowd")});
}

TEST_CASE("a faulty setting is told although the notes of its folder fill the list",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    folder.emptyFiles(PackageLimits::kMostFindings);
    const test::HostileFolderBuilder place("addon-run-report");
    const auto file = place.path() / "report.json";
    AddonRunCommand command{std::string(kGameVersion), &soundGameWords};

    const auto run = test::recordVerbRun({"--addon-run", paths::utf8(folder.path()), "--setting",
                                          "crowed=3", "--report", paths::utf8(file)},
                                         {{.verb = AddonVerb::Run, .command = command}});

    REQUIRE(run.answer.has_value());
    CHECK(run.answer->exitCode == 1);
    CHECK(run.output.contains(":0:0 error setting.undeclared name=crowed\n"));
    CHECK(run.output.ends_with(" note check.refused errors=1\n"));
    const Json report = Json::parse(readTextFile(file));
    const Json& findings = report.at("findings");
    const auto firstError = std::ranges::find_if(
        findings, [](const Json& finding) { return finding.at("severity") == "error"; });
    REQUIRE(firstError != findings.end());
    CHECK(firstError->at("code") == "setting.undeclared");
    CHECK(firstError->at("values") == Json{{"name", "crowed"}});
    CHECK(report.at("refusal") == firstError->at("code"));
}

TEST_CASE("a refused folder tells its own errors and nothing of the settings",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    test::FolderRecipeFactory::create("evening-walk-folder-without-a-manifest", folder);
    const RunFolder run = runOf(folder, {{.name = "crowed", .value = "3"}});
    CHECK_FALSE(run.accepted.has_value());
    REQUIRE(run.findings.size() == 1);
    CHECK(run.findings.front().code == AddonCode::PackNoManifest);
}

TEST_CASE("a folder that is not there could not be judged", "[game][addons][verbs]") {
    const test::HostileFolderBuilder folder("addon-run");
    AddonRunCommand command{std::string(kGameVersion), &soundGameWords};
    const auto run = test::recordVerbRun({"--addon-run", paths::utf8(folder.path() / "not-there")},
                                         {{.verb = AddonVerb::Run, .command = command}});
    REQUIRE(run.answer.has_value());
    CHECK(run.answer->exitCode == 3);
    CHECK_FALSE(run.answer->continuesAsGame);
    CHECK(run.output.contains(" error file.unreadable os="));
    CHECK(run.output.ends_with(" note check.failed reason=io\n"));
}

TEST_CASE("words that the game refuses are a fault of the usage before the folder is looked at",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-run");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    Words seen;
    AddonRunCommand command{std::string(kGameVersion),
                            [&seen](std::span<const std::string_view> words) {
                                seen.assign(words.begin(), words.end());
                                return std::string("the frames are no number");
                            }};
    const auto run = test::recordVerbRun(
        {"--addon-run", paths::utf8(folder.path()), "--setting", "crowed=3", "--frames", "x"},
        {{.verb = AddonVerb::Run, .command = command}});
    REQUIRE(run.answer.has_value());
    CHECK(run.answer->exitCode == 2);
    CHECK_FALSE(run.answer->continuesAsGame);
    CHECK(run.answer->runnable == nullptr);
    CHECK(run.output == "-:0:0 note check.usage\n");
    CHECK(run.log.contains("the frames are no number"));
    CHECK(seen == Words{"--frames", "x"});
}
