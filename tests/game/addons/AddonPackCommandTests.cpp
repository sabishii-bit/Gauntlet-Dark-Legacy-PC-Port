#include <algorithm>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"
#include "engine/platform/SystemRefusal.h"

#include "AcceptedAddonAdapter.h"
#include "FolderRecipeFactory.h"
#include "LogCapture.h"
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
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;
using Names = std::vector<std::string>;
using Sample = test::SampleTextFlyweight;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kJudgedPath = "a/walk";
constexpr std::string_view kOlderFile = "an older file";
constexpr std::string_view kWalkPackage =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";
constexpr SystemRefusal kFull{
    .number =
        std::ranges::find(kRefusalNumbers, RefusalMeaning::Full, &RefusalNumber::meaning)->number};
#ifdef _WIN32
constexpr SystemRefusal kExists{.number = 183};
constexpr SystemRefusal kFolderAbsent{.number = 3};
#else
constexpr SystemRefusal kExists{.number = EEXIST};
constexpr SystemRefusal kFolderAbsent{.number = ENOENT};
#endif

struct PackedFolder {
    std::optional<AcceptedAddon> accepted;
    std::vector<Finding> findings;
};

EscapedText judgedPath() {
    return FileNameTextAdapter::fromBytes(kJudgedPath);
}

PackedFolder packed(const std::filesystem::path& folder, const std::filesystem::path& target,
                    const std::filesystem::path& installation = {},
                    std::shared_ptr<StoreFileSystem> fileSystem =
                        std::make_shared<PlatformStoreFileSystemAdapter>()) {
    AddonVerbRequest request;
    request.verb = AddonVerb::Pack;
    request.arguments = {paths::utf8(folder), paths::utf8(target)};
    FindingListBuilder findings(judgedPath());
    const auto outcome = AddonPackCommand{std::string(kGameVersion),
                                          OutputPlaceRuleChain(installation), std::move(fileSystem)}
                             .perform(request, judgedPath(), findings);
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

class WatchedPack {
public:
    WatchedPack()
        : m_place("addon-pack"), m_walk("addon-pack/walk"),
          m_disk(std::make_shared<RecordingFileSystemProxy>(m_platform, m_place.path())) {
        test::FolderRecipeFactory::create("evening-walk-folder", m_walk);
        m_place.file("walk.gwad", kOlderFile);
    }

    std::filesystem::path place() const { return m_place.path(); }
    std::filesystem::path target() const { return m_place.path() / "walk.gwad"; }
    RecordingFileSystemProxy& disk() const { return *m_disk; }

    PackedFolder packTo(const std::filesystem::path& target) const {
        return packed(m_walk.path(), target, {}, m_disk);
    }
    PackedFolder pack() const { return packTo(target()); }

    std::vector<StoreCallKind> steps() const {
        std::vector<StoreCallKind> kinds;
        std::ranges::transform(m_disk->calls(), std::back_inserter(kinds), &StoreCall::kind);
        return kinds;
    }

    std::vector<Finding> refusedWith(SystemRefusal refusal) const {
        return {Finding{.path = FileNameTextAdapter::fromBytes(paths::utf8(target())),
                        .code = AddonCode::PackOutput,
                        .values = {RefusalValue::ofInteger(refusal.number)}}};
    }

private:
    test::HostileFolderBuilder m_place;
    test::HostileFolderBuilder m_walk;
    PlatformStoreFileSystemAdapter m_platform;
    std::shared_ptr<RecordingFileSystemProxy> m_disk;
};

class CurrentFolder {
public:
    explicit CurrentFolder(const std::filesystem::path& folder)
        : m_before(std::filesystem::current_path()) {
        std::filesystem::current_path(folder);
    }
    ~CurrentFolder() {
        std::error_code ignored;
        std::filesystem::current_path(m_before, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(CurrentFolder);

private:
    std::filesystem::path m_before;
};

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
                                .values = {RefusalValue::ofInteger(kFolderAbsent.number)}}});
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
    const std::string number = std::to_string(kFolderAbsent.number);
    CHECK(run.output.contains(" note pack.left-out "));
    CHECK(run.output.ends_with("\n" + FileNameTextAdapter::fromBytes(lost).text() +
                               ":0:0 error pack.output os=" + number + "\n" + judged +
                               ":0:0 note check.truncated\n" + judged +
                               ":0:0 note check.failed reason=io\n"));
    CHECK(readTextFile(report).contains(R"("code":"pack.output","values":{"os":)" + number + "}"));
}

TEST_CASE("a packed file has reached the device before it takes the name of the package",
          "[game][addons][verbs]") {
    const WatchedPack watched;

    CHECK(watched.pack().accepted.has_value());

    using enum StoreCallKind;
    REQUIRE(watched.steps() == std::vector{Create, Write, Flush, Close, Replace, FlushFolder});
    const std::vector<StoreCall>& calls = watched.disk().calls();
    const std::string pending = paths::utf8(calls.front().name);
    CHECK(pending.starts_with("walk.gwad."));
    CHECK(pending.ends_with(".part"));
    CHECK(calls.at(1).bytes == 609);
    CHECK(calls.at(4).name == calls.front().name);
    CHECK(calls.at(4).target == std::filesystem::path("walk.gwad"));
    CHECK(calls.at(5).name == std::filesystem::path("."));
    CHECK(idOfFile(watched.target()) == kWalkPackage);
}

TEST_CASE("a refusal at any step of the writing leaves the older file and nothing beside it",
          "[game][addons][verbs]") {
    using enum StoreCallKind;
    const std::vector<StoreCallKind> steps{Create, Write, Flush, Close, Replace};
    for (const StoreCallKind refused : steps) {
        CAPTURE(static_cast<int>(refused));
        const WatchedPack watched;
        watched.disk().refuse({.kind = refused}, kFull);

        const PackedFolder pack = watched.pack();

        CHECK_FALSE(pack.accepted.has_value());
        CHECK(pack.findings == watched.refusedWith(kFull));
        CHECK(readTextFile(watched.target()) == kOlderFile);
        CHECK(namesIn(watched.place()) == Names{"walk", "walk.gwad"});
        CHECK(std::ranges::contains(watched.steps(), Replace) == (refused == Replace));
    }
}

TEST_CASE("a stop at any step of the writing leaves the older file or the whole package",
          "[game][addons][verbs]") {
    const auto stop =
        GENERATE(&RecordingFileSystemProxy::stopBefore, &RecordingFileSystemProxy::stopWithin,
                 &RecordingFileSystemProxy::stopAfter);
    for (usize step = 1; step <= 6; ++step) {
        CAPTURE(step);
        const WatchedPack watched;
        (watched.disk().*stop)({.nth = step});

        watched.pack();

        CHECK(watched.disk().isStopped());
        CHECK((readTextFile(watched.target()) == kOlderFile ||
               idOfFile(watched.target()) == kWalkPackage));
    }
}

TEST_CASE("a folder that cannot be flushed is noted in the log and the package stands",
          "[game][addons][verbs]") {
    const WatchedPack watched;
    watched.disk().refuse({.kind = StoreCallKind::FlushFolder}, kFull);

    std::optional<PackedFolder> pack;
    const std::string log = test::errorTextWhile([&] { pack = watched.pack(); });

    REQUIRE(pack.has_value());
    CHECK(pack->findings.empty());
    CHECK(pack->accepted.has_value());
    CHECK(idOfFile(watched.target()) == kWalkPackage);
    CHECK(log.contains("flushed to the device (" + std::to_string(kFull.number) + ")"));
}

TEST_CASE("a name that is taken beside the package is drawn again, five times at most",
          "[game][addons][verbs]") {
    const usize taken = GENERATE(usize{4}, usize{5});
    CAPTURE(taken);
    const WatchedPack watched;
    for (usize draw = 1; draw <= taken; ++draw) {
        watched.disk().refuse({.kind = StoreCallKind::Create, .nth = draw}, kExists);
    }

    const PackedFolder pack = watched.pack();

    CHECK(pack.accepted.has_value() == (taken == 4));
    CHECK(pack.findings == (taken == 4 ? std::vector<Finding>{} : watched.refusedWith({})));
    CHECK((readTextFile(watched.target()) == kOlderFile) == (taken == 5));
    CHECK(namesIn(watched.place()) == Names{"walk", "walk.gwad"});
    CHECK(std::ranges::count(watched.steps(), StoreCallKind::Create) == 5);
    CHECK(watched.disk().calls().at(0).name != watched.disk().calls().at(1).name);
}

TEST_CASE("a package named without a folder is written into the current one and flushed there",
          "[game][addons][verbs]") {
    const WatchedPack watched;
    const CurrentFolder current(watched.place());

    CHECK(watched.packTo("walk.gwad").accepted.has_value());

    CHECK(idOfFile(watched.target()) == kWalkPackage);
    const StoreCall& last = watched.disk().calls().back();
    CHECK(last.kind == StoreCallKind::FlushFolder);
    CHECK_FALSE(last.name.empty());
    CHECK(std::filesystem::equivalent(watched.place() / last.name, watched.place()));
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
