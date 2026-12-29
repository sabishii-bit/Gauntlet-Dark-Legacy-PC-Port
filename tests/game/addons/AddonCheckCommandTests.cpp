#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "FileRecipeFactory.h"
#include "FolderRecipeFactory.h"
#include "TestSupport.h"
#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/AddonVerbRequestBuilder.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Bytes = std::vector<u8>;

constexpr std::string_view kJudgedPath = "a/walk.gwad";
constexpr std::string_view kGameVersion = "1.2.0-beta";

struct CheckedFile {
    std::optional<AcceptedAddon> accepted;
    std::vector<Finding> findings;
};

struct SeenRequest {
    IntakeDepth depth = IntakeDepth::Definitions;
    u64 mostFileBytes = 0;
    bool expectsAnId = true;
};

CheckedFile checked(AddonCheckCommand& check, const std::filesystem::path& path,
                    AddonCheckDepth depth = AddonCheckDepth::Full) {
    AddonVerbRequest request;
    request.arguments = {paths::utf8(path)};
    request.depth = depth;
    FindingListBuilder findings{std::string(kJudgedPath)};
    auto accepted = check.perform(request, kJudgedPath, findings);
    return {.accepted = std::move(accepted), .findings = findings.build()};
}

CheckedFile checked(const std::filesystem::path& path,
                    AddonCheckDepth depth = AddonCheckDepth::Full) {
    AddonCheckCommand check{std::string(kGameVersion)};
    return checked(check, path, depth);
}

std::optional<std::string> refusedArgument(const std::filesystem::path& path,
                                           const std::vector<std::string>& options) {
    std::vector<std::string> words{"--addon-check", paths::utf8(path)};
    words.insert(words.end(), options.begin(), options.end());
    const std::vector<std::string_view> views(words.begin(), words.end());
    const auto request = AddonVerbRequestBuilder::build(views);
    REQUIRE(request.has_value());
    REQUIRE_FALSE(request->fault.has_value());
    const auto fault = AddonCheckCommand(std::string(kGameVersion)).usageFault(*request);
    return fault ? fault->argument : std::nullopt;
}

std::filesystem::path fileWith(const Bytes& bytes) {
    const auto path = test::scratchDirectory("addon-check") / "walk.gwad";
    writeFile(path, bytes);
    return path;
}

std::filesystem::path fileOf(std::string_view input) {
    return fileWith(test::FileRecipeFactory::create(input).bytes.value());
}

std::filesystem::path presetThatNeeds(std::string_view lowestGame) {
    return fileWith(
        test::HostilePackageBuilder()
            .part("addon.json", R"({"format":1,"id":"quiet-room","version":[2,10,3],"api":1,)"
                                R"("draft":1,"title":"Quiet Room","game":{"min":)" +
                                    std::string(lowestGame) +
                                    R"(},"uses":[],"provides":[{"kind":"room-preset",)"
                                    R"("name":"rules","auto-aim":false}]})")
            .build()
            .bytes);
}

std::filesystem::path presetBeforeStageList() {
    return fileWith(
        test::HostilePackageBuilder()
            .part("addon.json",
                  R"({"format":1,"id":"both-kinds","version":[1,0,0],"api":1,"draft":1,)"
                  R"("title":"Both Kinds","uses":[],"provides":[)"
                  R"({"kind":"room-preset","name":"rules","auto-aim":true},)"
                  R"({"kind":"room-preset","name":"other-rules","auto-aim":false},)"
                  R"({"kind":"stage-list","name":"walkers","list":"shared/a.json"}],)"
                  R"("palette":[{"name":"w","kind":"enemy","ref":"base:enemies#GRU"}]})")
            .part("shared/a.json",
                  R"({"format":1,"levels":{"base:G1":[{"id":"a","what":"w","point":[0,0,0]}]}})")
            .build()
            .bytes);
}

std::optional<AcceptedAddon> acceptedWith(PackageClass packageClass, SaveEffect effect) {
    AddonCheckCommand check(std::string(kGameVersion), [=](const IntakeRequest& request) {
        IntakeResult result = PackageIntakeFacade::read(request);
        result.accepted.value().facts.packageClass = packageClass;
        result.accepted.value().facts.saveEffect = effect;
        return result;
    });
    return checked(check, fileOf("evening-walk-package")).accepted;
}

} // namespace

TEST_CASE("a file that is not there gives the system's number for it", "[game][addons][verbs]") {
    const auto file = checked(test::scratchDirectory("addon-check") / "not-there.gwad");
    CHECK_FALSE(file.accepted.has_value());
    REQUIRE(file.findings.size() == 1);
    CHECK(file.findings.front().path == kJudgedPath);
    CHECK(file.findings.front().code == AddonCode::FileUnreadable);
    CHECK(file.findings.front().values.front() == RefusalValue::ofInteger(2));
}

TEST_CASE("a folder is accepted with the facts of the file that packing would give",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-check-folder");
    test::FolderRecipeFactory::create("evening-walk-folder-with-a-readme", folder);
    const auto fromFolder = checked(folder.path());
    REQUIRE(fromFolder.findings.size() == 1);
    CHECK(fromFolder.findings.front().code == AddonCode::PackLeftOut);
    CHECK(fromFolder.findings.front().path == std::string(kJudgedPath) + "/README.md");
    REQUIRE(fromFolder.accepted.has_value());
    const auto fromFile = checked(fileOf("evening-walk-package"));
    REQUIRE(fromFile.accepted.has_value());
    CHECK(fromFolder.accepted->package == fromFile.accepted->package);
    CHECK(fromFolder.accepted->bytes == fromFile.accepted->bytes);
    CHECK(fromFolder.accepted->parts == fromFile.accepted->parts);
    CHECK(fromFolder.accepted->kinds == fromFile.accepted->kinds);
    CHECK(fromFolder.accepted->saveEffect == fromFile.accepted->saveEffect);
}

TEST_CASE("a refused folder gives every error and no facts", "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-check-folder");
    test::FolderRecipeFactory::create(
        "evening-walk-folder-with-the-id-evening-and-a-summary-of-161-characters", folder);
    const auto refused = checked(folder.path());
    CHECK_FALSE(refused.accepted.has_value());
    REQUIRE(refused.findings.size() == 2);
    CHECK(refused.findings.front().code == AddonCode::ManifestId);
    CHECK(refused.findings.back().code == AddonCode::ManifestText);
}

TEST_CASE("the depth of the check is a fault of the usage for a folder alone",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder folder("addon-check-folder");
    for (const std::string_view depth : {"manifest", "full"}) {
        CAPTURE(depth);
        CHECK(refusedArgument(folder.path(), {"--depth", std::string(depth)}) == "--depth");
        CHECK_FALSE(
            refusedArgument(fileOf("evening-walk-package"), {"--depth", std::string(depth)}));
    }
    CHECK_FALSE(refusedArgument(folder.path(), {}));
    CHECK_FALSE(refusedArgument(folder.path() / "not-there", {"--depth", "full"}));
}

TEST_CASE("a report may not take the place of a source of the folder", "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-check-folder");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    const std::filesystem::path file = fileOf("evening-walk-package");
    for (const std::string_view inside : {"addon.json", "shared/stages.json", "shared/report.json",
                                          "local/report.json", "shared/../addon.json"}) {
        CAPTURE(inside);
        const std::string report = paths::genericUtf8(folder.path()) + "/" + std::string(inside);
        CHECK(refusedArgument(folder.path(), {"--report", report}) == report);
        CHECK_FALSE(refusedArgument(file, {"--report", report}));
    }
    for (const std::string_view elsewhere :
         {"report.json", "../report.json", "shared/../report.json", "../shared/report.json"}) {
        CAPTURE(elsewhere);
        const std::string report = paths::genericUtf8(folder.path()) + "/" + std::string(elsewhere);
        CHECK_FALSE(refusedArgument(folder.path(), {"--report", report}));
    }
}

TEST_CASE("only the full depth looks into the definitions", "[game][addons][verbs]") {
    const auto path = fileOf("definition-with-format-2");
    const auto first = checked(path, AddonCheckDepth::Manifest);
    CHECK(first.accepted.has_value());
    CHECK(first.findings.empty());

    const auto full = checked(path, AddonCheckDepth::Full);
    CHECK_FALSE(full.accepted.has_value());
    REQUIRE(full.findings.size() == 1);
    CHECK(full.findings.front().code == AddonCode::DefinitionFormat);
    CHECK(full.findings.front().part == "shared/stages.json");
}

TEST_CASE("intake is asked for the greatest file and for no certain package",
          "[game][addons][verbs]") {
    SeenRequest seen;
    AddonCheckCommand check(std::string(kGameVersion), [&seen](const IntakeRequest& request) {
        seen = {.depth = request.depth,
                .mostFileBytes = request.mostFileBytes,
                .expectsAnId = request.expectedId.has_value()};
        return IntakeResult{};
    });
    const auto path = fileOf("evening-walk-package");
    const auto unanswered = checked(check, path);
    CHECK_FALSE(unanswered.accepted.has_value());
    CHECK(unanswered.findings.empty());
    CHECK(seen.depth == IntakeDepth::Full);
    CHECK(seen.mostFileBytes == 268'435'456);
    CHECK_FALSE(seen.expectsAnId);
    checked(check, path, AddonCheckDepth::Manifest);
    CHECK(seen.depth == IntakeDepth::Manifest);
}

TEST_CASE("an accepted add-on tells what its manifest leaves out as absent",
          "[game][addons][verbs]") {
    const auto preset = checked(presetThatNeeds("[1,2,0]"));
    CHECK(preset.findings.empty());
    REQUIRE(preset.accepted.has_value());
    CHECK(preset.accepted->addon == "quiet-room");
    CHECK(preset.accepted->title == "Quiet Room");
    CHECK(preset.accepted->version == "2.10.3");
    CHECK_FALSE(preset.accepted->author.has_value());
    CHECK_FALSE(preset.accepted->summary.has_value());
    CHECK_FALSE(preset.accepted->license.has_value());
    CHECK(preset.accepted->parts == 1);
    CHECK_FALSE(preset.accepted->scripts);
    CHECK_FALSE(preset.accepted->packRevision.has_value());
}

TEST_CASE("the kinds of an add-on stand once each in the order of their numbers",
          "[game][addons][verbs]") {
    const auto both = checked(presetBeforeStageList());
    CHECK(both.findings.empty());
    REQUIRE(both.accepted.has_value());
    CHECK(both.accepted->kinds == std::vector<std::string>{"stage-list", "room-preset"});
}

TEST_CASE("the class and the effect on a save are told by their words", "[game][addons][verbs]") {
    const auto shared = acceptedWith(PackageClass::Shared, SaveEffect::Play);
    REQUIRE(shared.has_value());
    CHECK(shared->packageClass == AddonWord::Shared);
    CHECK(shared->saveEffect == AddonWord::Play);
    const auto local = acceptedWith(PackageClass::Local, SaveEffect::None);
    REQUIRE(local.has_value());
    CHECK(local->packageClass == AddonWord::Local);
    CHECK(local->saveEffect == AddonWord::None);
    CHECK_THROWS_AS(acceptedWith(PackageClass::Shared, SaveEffect::More), std::logic_error);
}

TEST_CASE("the version of the game is compared without what follows its three numbers",
          "[game][addons][verbs]") {
    for (const std::string_view version : {"1.2.0", "1.2.0-beta", "1.2.0-beta.7", "1.2.0+5.6"}) {
        CAPTURE(version);
        AddonCheckCommand check{std::string(version)};
        CHECK(checked(check, presetThatNeeds("[1,2,0]")).accepted.has_value());
        const auto older = checked(check, presetThatNeeds("[1,2,1]"));
        REQUIRE(older.findings.size() == 1);
        CHECK(older.findings.front().code == AddonCode::GameTooOld);
    }
}

TEST_CASE("a version of the game without three numbers judges nothing", "[game][addons][verbs]") {
    const auto path = fileOf("evening-walk-package");
    for (const std::string_view version :
         {"", "1.2", "1.2.", "1.2.0.4", "1.x.0", "1.2.0x", "1.2.65536", "-1.2.0"}) {
        CAPTURE(version);
        AddonCheckCommand check{std::string(version)};
        CHECK_THROWS_AS(checked(check, path), std::invalid_argument);
    }
}
