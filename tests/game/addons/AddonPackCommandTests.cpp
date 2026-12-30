#include <algorithm>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "AcceptedAddonAdapter.h"
#include "FolderRecipeFactory.h"
#include "RecordedVerbRun.h"
#include "SampleTextFlyweight.h"
#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Names = std::vector<std::string>;
using Sample = test::SampleTextFlyweight;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kJudgedPath = "a/walk";
constexpr std::string_view kOlderFile = "an older file";
constexpr std::string_view kWalkPackage =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";

struct PackedFolder {
    std::optional<AcceptedAddon> accepted;
    std::vector<Finding> findings;
};

EscapedText judgedPath() {
    return FileNameTextAdapter::fromBytes(kJudgedPath);
}

PackedFolder packed(const std::filesystem::path& folder, const std::filesystem::path& target,
                    const std::filesystem::path& installation = {}) {
    AddonVerbRequest request;
    request.verb = AddonVerb::Pack;
    request.arguments = {paths::utf8(folder), paths::utf8(target)};
    FindingListBuilder findings(judgedPath());
    const auto outcome =
        AddonPackCommand{std::string(kGameVersion), OutputPlaceRuleChain(installation)}.perform(
            request, judgedPath(), findings);
    return {.accepted = test::AcceptedAddonAdapter::fromOutcome(outcome),
            .findings = findings.build()};
}

std::string idOfFile(const std::filesystem::path& file) {
    AddonVerbRequest request;
    request.arguments = {paths::utf8(file)};
    FindingListBuilder findings(judgedPath());
    const auto accepted = test::AcceptedAddonAdapter::fromOutcome(
        AddonCheckCommand{std::string(kGameVersion)}.perform(request, judgedPath(), findings));
    return accepted ? accepted->package : std::string();
}

test::RecordedVerbRun packRun(const std::vector<std::string>& words) {
    AddonPackCommand command{std::string(kGameVersion), test::noInstallation()};
    return test::recordVerbRun(words, {{.verb = AddonVerb::Pack, .command = command}});
}

Names namesIn(const std::filesystem::path& folder) {
    Names names;
    std::ranges::transform(std::filesystem::directory_iterator(folder), std::back_inserter(names),
                           [](const std::filesystem::directory_entry& entry) {
                               return paths::utf8(entry.path().filename());
                           });
    std::ranges::sort(names);
    return names;
}

} // namespace

TEST_CASE("a sound folder becomes one file that the check accepts as the same package",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-pack");
    test::HostileFolderBuilder walk("addon-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    const auto target = place.path() / "walk.gwad";

    const PackedFolder pack = packed(walk.path(), target);

    CHECK(pack.findings.empty());
    REQUIRE(pack.accepted.has_value());
    CHECK(pack.accepted->package == kWalkPackage);
    CHECK(pack.accepted->bytes == 609);
    CHECK(pack.accepted->packRevision == FolderPackFacade::kPackRevision);
    CHECK(pack.accepted->runnable == nullptr);
    CHECK(std::filesystem::file_size(target) == 609);
    CHECK(idOfFile(target) == kWalkPackage);
    CHECK(namesIn(place.path()) == Names{"walk", "walk.gwad"});
}

TEST_CASE("a new package takes the place of an older file and is never written into it",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder place("addon-pack");
    test::HostileFolderBuilder walk("addon-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    const std::string older(2000, 'x');
    place.file("walk.gwad", older);
    std::filesystem::create_hard_link(place.path() / "walk.gwad", place.path() / "older.gwad");

    CHECK(packed(walk.path(), place.path() / "walk.gwad").accepted.has_value());

    CHECK(idOfFile(place.path() / "walk.gwad") == kWalkPackage);
    CHECK(readTextFile(place.path() / "older.gwad") == older);
    CHECK(namesIn(place.path()) == Names{"older.gwad", "walk", "walk.gwad"});
}

TEST_CASE("a package that lies in its own folder is left out of the next one",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder walk("addon-pack");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    const auto target = walk.path() / "walk.gwad";

    CHECK(packed(walk.path(), target).findings.empty());
    const PackedFolder again = packed(walk.path(), target);

    REQUIRE(again.findings.size() == 1);
    CHECK(again.findings.front().code == AddonCode::PackLeftOut);
    REQUIRE(again.accepted.has_value());
    CHECK(again.accepted->package == kWalkPackage);
    CHECK(idOfFile(target) == kWalkPackage);
}

TEST_CASE("a folder with an error writes no package and leaves an older one as it was",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder place("addon-pack");
    test::HostileFolderBuilder walk("addon-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder-with-the-kind-stage-lits", walk);
    place.file("older.gwad", kOlderFile);

    for (const std::string_view name : {"older.gwad", "new.gwad"}) {
        CAPTURE(name);
        const PackedFolder pack = packed(walk.path(), place.path() / name);
        CHECK_FALSE(pack.accepted.has_value());
        REQUIRE(pack.findings.size() == 1);
        CHECK(pack.findings.front().code == AddonCode::KindUnknown);
    }
    const PackedFolder missing = packed(place.path() / "not-there", place.path() / "older.gwad");
    CHECK_FALSE(missing.accepted.has_value());
    REQUIRE(missing.findings.size() == 1);
    CHECK(missing.findings.front().code == AddonCode::FileUnreadable);

    CHECK(readTextFile(place.path() / "older.gwad") == kOlderFile);
    CHECK(namesIn(place.path()) == Names{"older.gwad", "walk"});
}

TEST_CASE("a package that cannot be written gives the system's number and leaves nothing behind",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder place("addon-pack");
    test::HostileFolderBuilder walk("addon-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);

    const auto lost = place.path() / "not there" / "walk.gwad";
    const PackedFolder intoNoFolder = packed(walk.path(), lost);
    CHECK_FALSE(intoNoFolder.accepted.has_value());
    REQUIRE(intoNoFolder.findings ==
            std::vector{Finding{.path = FileNameTextAdapter::fromBytes(paths::utf8(lost)),
                                .code = AddonCode::PackOutput,
                                .values = {RefusalValue::ofInteger(2)}}});
    CHECK(intoNoFolder.findings.front().path.text().contains("not%20there"));

    place.folder("taken.gwad");
    const PackedFolder ontoAFolder = packed(walk.path(), place.path() / "taken.gwad");
    CHECK_FALSE(ontoAFolder.accepted.has_value());
    REQUIRE(ontoAFolder.findings.size() == 1);
    CHECK(ontoAFolder.findings.front().code == AddonCode::PackOutput);
    CHECK(ontoAFolder.findings.front().values.front().integer > 0);

    CHECK(namesIn(place.path()) == Names{"taken.gwad", "walk"});
    CHECK(namesIn(place.path() / "taken.gwad").empty());
}

TEST_CASE("no package is packed into the add-ons' folder of the installation",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder game("addon-pack");
    test::HostileFolderBuilder walk("addon-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    const auto intoTheStore = [&](std::string_view target) {
        const auto inside = game.path() / target;
        const PackedFolder pack = packed(walk.path(), inside, game.path());
        CHECK_FALSE(pack.accepted.has_value());
        CHECK(pack.findings ==
              std::vector{Finding{.path = FileNameTextAdapter::fromBytes(paths::utf8(inside)),
                                  .code = AddonCode::StoreTargetInside}});
    };

    intoTheStore("addons");
    intoTheStore("addons/walk.gwad");
    CHECK(namesIn(game.path()) == Names{"walk"});

    game.file("addons/packages/older.gwad", kOlderFile);
    intoTheStore("addons/packages/older.gwad");
    intoTheStore("addons/packages/walk.gwad");
    CHECK(readTextFile(game.path() / "addons/packages/older.gwad") == kOlderFile);
    CHECK(namesIn(game.path() / "addons/packages") == Names{"older.gwad"});

    CHECK(packed(walk.path(), game.path() / "walk.gwad", game.path()).accepted.has_value());
}

TEST_CASE("a package that cannot be written is told although the notes of its folder fill the list",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-pack");
    test::HostileFolderBuilder walk("addon-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    walk.emptyFiles(PackageLimits::kMostFindings);
    const auto report = place.path() / "report.json";
    const std::string folder = paths::genericUtf8(walk.path());
    const std::string lost = paths::genericUtf8(place.path() / "not-there" / "walk.gwad");

    const auto run =
        packRun({"--addon-pack", folder, lost, "--report", paths::genericUtf8(report)});

    REQUIRE(run.answer.has_value());
    CHECK(run.answer->exitCode == 3);
    const std::string judged = FileNameTextAdapter::fromBytes(folder).text();
    CHECK(run.output.contains(" note pack.left-out "));
    CHECK(run.output.ends_with(
        "\n" + FileNameTextAdapter::fromBytes(lost).text() + ":0:0 error pack.output os=2\n" +
        judged + ":0:0 note check.truncated\n" + judged + ":0:0 note check.failed reason=io\n"));
    CHECK(readTextFile(report).contains(R"("code":"pack.output","values":{"os":2})"));
}

TEST_CASE("a package may not take the place of a source of its folder", "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-pack");
    test::HostileFolderBuilder walk("addon-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    const std::string report = paths::genericUtf8(place.path() / "report.json");
    for (const std::string_view source : {"addon.json", "shared/stages.json", "local/walk.gwad"}) {
        CAPTURE(source);
        std::filesystem::remove(place.path() / "report.json");
        const std::string target = paths::genericUtf8(walk.path() / source);
        const auto run =
            packRun({"--addon-pack", paths::utf8(walk.path()), target, "--report", report});
        REQUIRE(run.answer.has_value());
        CHECK(run.answer->exitCode == 2);
        CHECK(run.output == "-:0:0 note check.usage argument=" +
                                FileNameTextAdapter::fromBytes(target).text() + "\n");
        CHECK(readTextFile(place.path() / "report.json").contains("check.usage"));
    }
    CHECK(readTextFile(walk.path() / Sample::kManifestName) == Sample::kWalk);
    CHECK(readTextFile(walk.path() / Sample::kStagesName) == Sample::kStages);
    CHECK(namesIn(walk.path()) == Names{"addon.json", "shared"});
}
