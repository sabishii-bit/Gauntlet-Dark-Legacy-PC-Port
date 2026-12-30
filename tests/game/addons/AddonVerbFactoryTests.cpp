#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "FileRecipeFactory.h"
#include "RecordedVerbRun.h"
#include "SampleTextFlyweight.h"
#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFactory.h"
#include "game/addons/AddonVerbFlyweight.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;
using Sample = test::SampleTextFlyweight;
using Words = std::vector<std::string>;

constexpr std::array kPerformedVerbs{
    AddonVerb::Check,
    AddonVerb::Pack,
    AddonVerb::Run,
};
constexpr std::string_view kGameVersion = "1.2.5-beta";
constexpr std::string_view kPackageId =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";
const std::filesystem::path kNoInstallation;
constexpr auto kSoundGameWords = [](std::span<const std::string_view>) { return std::string(); };

static_assert(!std::is_copy_constructible_v<AddonVerbFactory>);
static_assert(!std::is_move_constructible_v<AddonVerbFactory>);
static_assert(!std::is_copy_assignable_v<AddonVerbFactory>);
static_assert(!std::is_move_assignable_v<AddonVerbFactory>);

test::RecordedVerbRun recorded(const AddonVerbFactory& factory, const Words& words) {
    const auto bindings = factory.bindings();
    return test::recordVerbRun(words,
                               std::vector<AddonVerbBinding>(bindings.begin(), bindings.end()),
                               ProgramStart::Sound, kGameVersion, factory.outputPlaces());
}

test::RecordedVerbRun recorded(const Words& words) {
    return recorded(AddonVerbFactory(std::string(kGameVersion), kSoundGameWords, kNoInstallation),
                    words);
}

bool isPerformed(AddonVerb verb) {
    return std::ranges::contains(kPerformedVerbs, verb);
}

Words wordsOf(const AddonVerbRow& verb) {
    Words words{std::string(verb.name)};
    for (const AddonWordKind kind : verb.arguments) {
        const bool isPlain = kind == AddonWordKind::Path || kind == AddonWordKind::SettingName ||
                             kind == AddonWordKind::SettingValue;
        words.emplace_back(isPlain ? "walk" : kPackageId);
    }
    return words;
}

void placeWalk(test::HostileFolderBuilder& folder, std::string_view lowestGame) {
    const std::string needs = R"("game":{"min":)" + std::string(lowestGame) + R"(},"uses":[],)";
    folder.file(Sample::kManifestName, Sample::changed(Sample::kWalk, R"("uses":[],)", needs))
        .file(Sample::kStagesName, Sample::kStages);
}

} // namespace

TEST_CASE("every verb that works is bound once and no other verb is", "[game][addons][verbs]") {
    const AddonVerbFactory factory(std::string(kGameVersion), kSoundGameWords, kNoInstallation);
    for (const AddonVerbRow& row : AddonVerbFlyweight::verbs()) {
        CAPTURE(row.name);
        const auto bound =
            std::ranges::count(factory.bindings(), row.verb, &AddonVerbBinding::verb);
        CHECK(bound == (isPerformed(row.verb) ? 1 : 0));
    }
    CHECK(factory.bindings().size() == kPerformedVerbs.size());
}

TEST_CASE("a verb that the factory does not bind has failed", "[game][addons][verbs]") {
    usize unbound = 0;
    for (const AddonVerbRow& row : AddonVerbFlyweight::verbs()) {
        if (isPerformed(row.verb)) {
            continue;
        }
        CAPTURE(row.name);
        const auto run = recorded(wordsOf(row));
        REQUIRE(run.answer.has_value());
        CHECK(run.answer->exitCode == 3);
        CHECK(run.output.ends_with(":0:0 note check.failed reason=internal\n"));
        ++unbound;
    }
    CHECK(unbound == AddonVerbFlyweight::verbs().size() - kPerformedVerbs.size());
}

TEST_CASE("every bound verb judges by the version of the game and its report names it",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-verb-factory");
    test::HostileFolderBuilder fitting("addon-verb-factory/fitting");
    test::HostileFolderBuilder newer("addon-verb-factory/newer");
    placeWalk(fitting, "[1,2,5]");
    placeWalk(newer, "[1,2,6]");
    const auto report = place.path() / "report.json";
    const auto wordsFor = [&](AddonVerb verb, const test::HostileFolderBuilder& folder) {
        Words words{std::string(AddonVerbFlyweight::verb(verb).name),
                    paths::genericUtf8(folder.path())};
        if (verb == AddonVerb::Pack) {
            words.push_back(paths::genericUtf8(place.path() / "walk.gwad"));
        }
        words.insert(words.end(), {"--report", paths::genericUtf8(report)});
        return words;
    };
    for (const AddonVerb verb : kPerformedVerbs) {
        CAPTURE(AddonVerbFlyweight::verb(verb).name);
        const auto accepted = recorded(wordsFor(verb, fitting));
        REQUIRE(accepted.answer.has_value());
        CHECK(accepted.answer->exitCode == 0);
        const Json acceptedReport = Json::parse(readTextFile(report));
        CHECK(acceptedReport.at("game").get<std::string>() == kGameVersion);
        CHECK("--" + acceptedReport.at("verb").get<std::string>() ==
              AddonVerbFlyweight::verb(verb).name);

        const auto refused = recorded(wordsFor(verb, newer));
        REQUIRE(refused.answer.has_value());
        CHECK(refused.answer->exitCode == 1);
        const Json refusedReport = Json::parse(readTextFile(report));
        CHECK(refusedReport.at("refusal") == "game.too-old");
        CHECK(refusedReport.at("findings").at(0).at("values") ==
              Json{{"needs", "1.2.6"}, {"have", "1.2.5"}});
    }
}

TEST_CASE("the words that a run leaves for the game are judged by the function that was given",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-verb-factory");
    placeWalk(folder, "[1,2,5]");
    std::vector<Words> judged;
    const AddonVerbFactory factory(
        std::string(kGameVersion),
        [&](std::span<const std::string_view> words) {
            judged.emplace_back(words.begin(), words.end());
            return std::string("the game takes no such word");
        },
        kNoInstallation);
    const auto run =
        recorded(factory, {"--addon-run", paths::genericUtf8(folder.path()), "--frames", "many"});
    REQUIRE(run.answer.has_value());
    CHECK(run.answer->exitCode == 2);
    CHECK(run.log.contains("the game takes no such word"));
    CHECK(judged == std::vector<Words>{{"--frames", "many"}});
}

TEST_CASE("the folder of the installation reaches the packing and the place of a report",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder game("addon-verb-factory");
    test::HostileFolderBuilder walk("addon-verb-factory/walk");
    placeWalk(walk, "[1,2,5]");
    const AddonVerbFactory factory(std::string(kGameVersion), kSoundGameWords, game.path());
    const std::string folder = paths::genericUtf8(walk.path());

    const auto packed = recorded(
        factory, {"--addon-pack", folder, paths::genericUtf8(game.path() / "addons/walk.gwad")});
    REQUIRE(packed.answer.has_value());
    CHECK(packed.answer->exitCode == 1);
    CHECK(packed.output.contains(":0:0 error store.target-inside\n"));

    const auto reported =
        recorded(factory, {"--addon-check", folder, "--report",
                           paths::genericUtf8(game.path() / "addons/report.json")});
    REQUIRE(reported.answer.has_value());
    CHECK(reported.answer->exitCode == 2);
    CHECK_FALSE(std::filesystem::exists(game.path() / "addons"));
}

TEST_CASE("a file is read through the intake that was given, and through the game's own without",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder folder("addon-verb-factory");
    const auto file = folder.path() / "walk.gwad";
    writeFile(file, test::FileRecipeFactory::create("evening-walk-package").bytes.value());
    const Words words{"--addon-check", paths::genericUtf8(file)};
    usize reads = 0;
    const AddonVerbFactory counting(std::string(kGameVersion), kSoundGameWords, kNoInstallation,
                                    [&](const IntakeRequest& request) {
                                        ++reads;
                                        return PackageIntakeFacade::read(request);
                                    });
    const auto counted = recorded(counting, words);
    CHECK(reads == 1);
    const auto plain = recorded(words);
    CHECK(reads == 1);
    for (const auto& run : {counted, plain}) {
        REQUIRE(run.answer.has_value());
        CHECK(run.answer->exitCode == 0);
    }
    CHECK(counted.output == plain.output);
}

TEST_CASE("the services that were given do the work of the packing", "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-verb-factory");
    test::HostileFolderBuilder walk("addon-verb-factory/walk");
    placeWalk(walk, "[1,2,5]");
    PlatformStoreFileSystemAdapter platform;
    const auto disk = std::make_shared<test::RecordingFileSystemProxy>(platform, place.path());
    disk->refuseWhile({.kind = test::StoreCallKind::Create}, test::recovered::kDenied,
                      [] { return true; });
    const AddonVerbFactory factory(std::string(kGameVersion), kSoundGameWords, kNoInstallation,
                                   &PackageIntakeFacade::read, {.fileSystem = disk});
    const auto target = place.path() / "walk.gwad";
    const Words words{"--addon-pack", paths::genericUtf8(walk.path()), paths::genericUtf8(target)};
    const auto refused = recorded(factory, words);
    REQUIRE(refused.answer.has_value());
    CHECK(refused.answer->exitCode == 3);
    CHECK(refused.output.contains(" error pack.output os="));
    CHECK_FALSE(std::filesystem::exists(target));

    const auto packed = recorded(words);
    REQUIRE(packed.answer.has_value());
    CHECK(packed.answer->exitCode == 0);
    CHECK(std::filesystem::exists(target));
}
