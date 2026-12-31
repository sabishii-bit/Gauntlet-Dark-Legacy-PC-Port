#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/SessionStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "LogCapture.h"
#include "TestSupport.h"
#include "game/addons/ClosedPipeFactory.h"
#include "game/addons/RunnableAddon.h"
#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/play/AddonPlayFacade.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/ArrivalLimits.h"
#include "game/addons/play/PlacementReport.h"

using namespace gdl;
using namespace gdl::test::session;
using namespace std::chrono_literals;
using game::AddonPlayFacade;
using game::AddonPlaySet;
using game::PlacementNote;
using game::PlacementWord;
using game::RunnableAddon;
using test::kSampleDay;
using test::SamplePackage;
using test::SampleTextFlyweight;
using test::StoreCallKind;
using test::recovered::in;
using test::recovered::kToday;
using test::recovered::Names;

namespace {

using SharedFolder = std::shared_ptr<const RunnableAddon>;
using SharedPlaySet = std::shared_ptr<const AddonPlaySet>;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kNoPreset;
constexpr std::string_view kAims = R"("auto-aim":true)";
constexpr std::string_view kAimsByHand = R"("auto-aim":false)";
constexpr std::string_view kPlaysHard = R"("difficulty":"hard")";
constexpr std::string_view kPlaysEasily = R"("difficulty":"easy")";
constexpr u32 kNoPlacements = 0;
constexpr u32 kBodiesOfATurn = 2;

std::string stagesPlacing(u32 placements) {
    return R"({"format":1,"levels":{"base:G1":[{"id":"dusk","limit":)" +
           std::to_string(placements / kBodiesOfATurn) + R"(,"what":"walker","count":)" +
           std::to_string(kBodiesOfATurn) + R"(,"point":[0,0,0]}]}})";
}

std::string manifestOf(std::string_view name, std::string_view preset, bool hasAList) {
    std::string provided;
    if (!preset.empty()) {
        provided = R"({"kind":"room-preset","name":"rules",)" + std::string(preset) + "}";
    }
    if (hasAList) {
        provided += provided.empty() ? "" : ",";
        provided += R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})";
    }
    return R"({"format":1,"id":")" + std::string(name) +
           R"(","version":[1,0,0],"api":1,"draft":1,"title":"Lantern Room","uses":[],"provides":[)" +
           provided + "]" +
           (hasAList ? R"(,"palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})"
                     : "}");
}

SamplePackage packed(std::string_view name, const test::HostilePackageBuilder& builder) {
    SamplePackage package{
        .addon = std::string(name), .version = 0, .bytes = builder.build().bytes, .id = {}};
    package.id =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package.bytes).build().id);
    return package;
}

SamplePackage withStages(std::string_view name, std::string_view preset, std::string_view stages) {
    test::HostilePackageBuilder builder;
    builder.part(SampleTextFlyweight::kManifestName, manifestOf(name, preset, true))
        .part(SampleTextFlyweight::kStagesName, stages);
    return packed(name, builder);
}

SamplePackage addonWith(std::string_view name, std::string_view preset,
                        u32 placements = kNoPlacements) {
    if (placements != kNoPlacements) {
        return withStages(name, preset, stagesPlacing(placements));
    }
    test::HostilePackageBuilder builder;
    builder.part(SampleTextFlyweight::kManifestName, manifestOf(name, preset, false));
    return packed(name, builder);
}

SamplePackage withAnUnsoundList(std::string_view name) {
    return withStages(name, kNoPreset,
                      SampleTextFlyweight::changed(stagesPlacing(2), "[0,0,0]", "[0,0]"));
}

AcceptedPackage acceptedOf(const SamplePackage& package, PackageClass packageClass) {
    AcceptedPackage accepted = *fromAFolder(package).mounted->package;
    accepted.facts.packageClass = packageClass;
    return accepted;
}

SharedFolder folderHolding(const std::vector<u8>& image, const SamplePackage& package,
                           PackageClass packageClass = PackageClass::Shared) {
    return std::make_shared<const RunnableAddon>(RunnableAddon{
        .folderPath = FileNameTextAdapter::fromBytes("evening-walk"),
        .image = image,
        .package = std::make_unique<const AcceptedPackage>(acceptedOf(package, packageClass)),
        .settingValues = {}});
}

SharedFolder folderOf(const SamplePackage& package) {
    return folderHolding(package.bytes, package);
}

std::vector<u8> changedBytesOf(const SamplePackage& package) {
    return test::recovered::withOtherBytes(package).bytes;
}

AddonSessionRequest playing(const SamplePackage& package, AddonSessionRequest request,
                            PackageClass packageClass = PackageClass::Shared) {
    AddonFromAFolder played = fromAFolder(package);
    MountedAddon mounted = *played.mounted;
    mounted.package = std::make_shared<const AcceptedPackage>(acceptedOf(package, packageClass));
    played.mounted = std::make_shared<const MountedAddon>(std::move(mounted));
    request.played = std::move(played);
    return request;
}

class PlayedRun {
public:
    explicit PlayedRun(SharedFolder folder = nullptr, std::FILE* output = nullptr)
        : m_play(m_session, std::string(kGameVersion), std::move(folder), output) {}
    ~PlayedRun() { m_session.close(); }
    GDL_NON_COPYABLE_NON_MOVABLE(PlayedRun);

    AddonPlayFacade& play() { return m_play; }
    const AddonSessionFacade& session() const { return m_session; }

    void open(AddonSessionRequest request) {
        request.useObserver = &m_play;
        m_session.open(std::move(request));
    }

    void close() { m_session.close(); }

    void stop(const SamplePackage& package) {
        m_session.noteStopped(idOf(package), AddonCode::PackageChanged);
    }

    void report(const SamplePackage& package, AddonCode code) {
        m_play.report(
            {.addon = idOf(package), .code = code, .subject = "walker", .level = "base:G1"});
    }

    void waitForRows(const Names& rows) const {
        waitFor([this] { return wordsOf(*m_session.mounted()); }, rows);
    }

    void waitForTheSet(const Names& addons) const {
        waitFor([this] { return addonsInPlay(); }, addons);
    }

    Names addonsInPlay() const {
        const SharedPlaySet set = m_play.setInPlay();
        Names names;
        for (const auto& addon : set->addons) {
            names.push_back(addon->addon);
        }
        return names;
    }

private:
    static void waitFor(const std::function<Names()>& ask, const Names& due) {
        const auto deadline = std::chrono::steady_clock::now() + kLongestTestWait;
        while (ask() != due && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
        REQUIRE(ask() == due);
    }

    AddonSessionFacade m_session;
    AddonPlayFacade m_play;
};

void switchOnInOrder(SessionStoreFixture& store, const std::vector<SamplePackage>& packages) {
    for (const SamplePackage& package : packages) {
        store.builder().switchedOn(package);
    }
    store.buildAfterAnEarlierOpening();
}

AddonRow mountedRowOf(const SamplePackage& package) {
    return {.id = idOf(package),
            .addon = package.addon,
            .packageClass = PackageClass::Shared,
            .kinds = {},
            .state = AddonRowState::Mounted,
            .mounted = fromAFolder(package).mounted};
}

std::shared_ptr<const MountedAddonList> listOf(std::vector<AddonRow> rows) {
    return std::make_shared<const MountedAddonList>(
        MountedAddonList{.mode = StoreMode::Writer, .settled = true, .rows = std::move(rows)});
}

usize linesWith(const Names& lines, std::string_view text) {
    return static_cast<usize>(std::ranges::count_if(
        lines, [text](const std::string& line) { return line.contains(text); }));
}

} // namespace

TEST_CASE("before the add-ons are mounted the set in play is there and empty",
          "[game][addons][play]") {
    PlayedRun run;
    REQUIRE(run.play().setInPlay() != nullptr);
    CHECK(run.addonsInPlay().empty());
    CHECK_FALSE(run.play().isReady());
    CHECK_FALSE(run.play().waitUntilReady(0ms));
    CHECK(game::ArrivalLimits::kLongestScenarioWait == 30s);
}

TEST_CASE("the mounted add-ons are in play in their order, with their lists and their preset",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kNoPreset, 10);
    const SamplePackage lamp = addonWith("lamp", kAims);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, lamp});
    PlayedRun run;
    const auto start = std::chrono::steady_clock::now();
    run.open(store.request());
    REQUIRE(run.play().waitUntilReady(kLongestTestWait));
    CHECK(std::chrono::steady_clock::now() - start < kLongestTestWait);
    CHECK(run.play().isReady());
    const SharedPlaySet set = run.play().setInPlay();
    CHECK(run.addonsInPlay() == Names{"walk", "lamp"});
    REQUIRE(set->addons.size() == 2);
    CHECK(set->addons.at(0)->stageLists.size() == 1);
    CHECK(set->addons.at(0)->origin == AddonOrigin::File);
    CHECK(set->addons.at(1)->stageLists.empty());
    CHECK(set->preset.autoAim == true);
    run.close();
    CHECK(store.callsOf(StoreCallKind::Open, in("packages", walk)) == 2);
    CHECK(store.callsOf(StoreCallKind::Open, in("packages", lamp)) == 1);
}

TEST_CASE("an add-on that is not mounted or not shared is not in play", "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    const SamplePackage lamp = addonWith("lamp", kAimsByHand);
    PlayedRun run;
    const auto setWith = [&](const std::function<void(AddonRow&)>& change) {
        AddonRow row = mountedRowOf(walk);
        change(row);
        run.play().takeList(listOf({row, mountedRowOf(lamp)}));
        return run.addonsInPlay();
    };
    CHECK(setWith([](AddonRow&) {}) == Names{"walk"});
    CHECK(setWith([](AddonRow& row) { row.packageClass = PackageClass::Local; }) == Names{"lamp"});
    for (const AddonRowState state :
         {AddonRowState::Pending, AddonRowState::LeftOut, AddonRowState::Stopped}) {
        CHECK(setWith([state](AddonRow& row) { row.state = state; }) == Names{"lamp"});
    }
}

TEST_CASE("an add-on with a stage list that was not read is not in play", "[game][addons][play]") {
    PlayedRun run;
    run.play().takeList(listOf(
        {mountedRowOf(addonWith("walk", kAims, 10)), mountedRowOf(addonWith("lamp", kPlaysHard))}));
    CHECK(run.addonsInPlay() == Names{"lamp"});
}

TEST_CASE("a scene keeps the set that it took, and an add-on that stops leaves the next one",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kNoPreset, 10);
    const SamplePackage lamp = addonWith("lamp", kAims);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, lamp});
    PlayedRun run;
    run.open(store.request());
    REQUIRE(run.play().waitUntilReady(kLongestTestWait));
    const SharedPlaySet taken = run.play().setInPlay();
    run.stop(walk);
    run.waitForTheSet({"lamp"});
    CHECK(taken->addons.size() == 2);
    CHECK(run.play().isReady());
}

TEST_CASE("the add-on of the folder is in play in every mode of the store",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims, 10);
    for (const UnusableStore& unusable : unusableStores()) {
        CAPTURE(unusable.name);
        SessionStoreFixture store;
        switchOnInOrder(store, {addonWith("lamp", kPlaysHard)});
        PlayedRun run(folderOf(walk));
        run.open(playing(walk, unusable.request(store)));
        REQUIRE(run.play().waitUntilReady(kLongestTestWait));
        const SharedPlaySet set = run.play().setInPlay();
        REQUIRE(run.addonsInPlay() == Names{"walk"});
        CHECK(set->addons.front()->origin == AddonOrigin::Folder);
        CHECK(set->addons.front()->stageLists.size() == 1);
        CHECK(set->preset.autoAim == true);
    }
}

TEST_CASE("a folder that can no longer be read is stopped, is told and is not in play",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    SessionStoreFixture store;
    switchOnInOrder(store, {addonWith("lamp", kPlaysHard)});
    const auto file = test::scratchDirectory("folder-in-play") / "output.txt";
    {
        const test::OutputFile output{test::error_stream::openForWriting(file)};
        REQUIRE(output != nullptr);
        PlayedRun run(folderHolding(changedBytesOf(walk), walk), output.get());
        run.open(playing(walk, store.request()));
        run.waitForRows({"lamp mounted", "walk stopped file.identity"});
        run.waitForTheSet({"lamp"});
    }
    CHECK(readTextFile(file).starts_with("evening-walk:0:0 warning file.identity"));

    PlayedRun unopened(folderHolding(changedBytesOf(walk), walk));
    unopened.play().begin();
    unopened.play().takeList(listOf({mountedRowOf(walk)}));
    CHECK(unopened.addonsInPlay().empty());
}

TEST_CASE("a folder of the player's own class is neither read nor in play",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    SessionStoreFixture store;
    switchOnInOrder(store, {addonWith("lamp", kPlaysHard)});
    PlayedRun run(folderHolding(changedBytesOf(walk), walk, PackageClass::Local));
    run.open(playing(walk, store.request(), PackageClass::Local));
    REQUIRE(run.play().waitUntilReady(kLongestTestWait));
    run.stop(addonWith("lamp", kPlaysHard));
    run.waitForRows({"lamp stopped package.changed", "walk mounted"});
    run.waitForTheSet({});
}

TEST_CASE("an add-on whose list cannot be read is stopped, and the next one plays",
          "[game][addons][play]") {
    const SamplePackage walk = withAnUnsoundList("walk");
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, addonWith("lamp", kAims)});
    PlayedRun run;
    run.open(store.request());
    run.waitForRows({"walk stopped definition.count", "lamp mounted"});
    run.waitForTheSet({"lamp"});
    run.close();
    CHECK(store.lastRunOf(walk) == "definition.count");
}

TEST_CASE("an add-on that clashes rests while the clash holds and keeps it in its last run",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    const SamplePackage lamp = addonWith("lamp", kAimsByHand);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, lamp});
    PlayedRun run;
    run.open(store.request());
    run.waitForRows({"walk mounted", "lamp mounted with definition.clash"});
    CHECK(run.addonsInPlay() == Names{"walk"});
    CHECK(run.play().setInPlay()->preset.autoAim == true);

    run.stop(walk);
    run.waitForRows({"walk stopped package.changed", "lamp mounted"});
    CHECK(run.addonsInPlay() == Names{"lamp"});
    CHECK(run.play().setInPlay()->preset.autoAim == false);
    run.close();
    CHECK(store.lastRunOf(walk) == "package.changed");
    CHECK(store.lastRunOf(lamp) == "definition.clash");
}

TEST_CASE("a start that meets the clash of the last one again writes nothing",
          "[game][addons][play]") {
    SessionStoreFixture store;
    switchOnInOrder(store, {addonWith("walk", kAims), addonWith("lamp", kAimsByHand)});
    const auto start = [&store] {
        PlayedRun run;
        run.open(store.request());
        run.waitForRows({"walk mounted", "lamp mounted with definition.clash"});
    };
    start();
    REQUIRE(store.open().mode == StoreMode::Writer);
    const test::FolderSnapshot before = store.picture();
    const usize publishes = store.publishes();
    start();
    CHECK(store.publishes() == publishes);
    CHECK(store.picture() == before);
}

TEST_CASE("an installed add-on that clashes with the folder alone rests and nothing is saved of it",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    const SamplePackage lamp = addonWith("lamp", kAimsByHand);
    SessionStoreFixture store;
    switchOnInOrder(store, {lamp});
    PlayedRun run(folderOf(walk));
    run.open(playing(walk, store.request()));
    run.waitForRows({"lamp mounted with definition.clash", "walk mounted"});
    CHECK(run.addonsInPlay() == Names{"walk"});
    run.close();
    CHECK(store.lastRunOf(lamp).empty());
}

TEST_CASE("an installed add-on that clashes with the folder and with another one keeps the clash",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    const SamplePackage maze = addonWith("maze", kPlaysHard);
    const SamplePackage lamp = addonWith("lamp", R"("difficulty":"easy","auto-aim":false)");
    SessionStoreFixture store;
    switchOnInOrder(store, {maze, lamp});
    PlayedRun run(folderOf(walk));
    run.open(playing(walk, store.request()));
    run.waitForRows({"maze mounted", "lamp mounted with definition.clash", "walk mounted"});
    CHECK(run.addonsInPlay() == Names{"walk", "maze"});
    run.close();
    CHECK(store.lastRunOf(maze).empty());
    CHECK(store.lastRunOf(lamp) == "definition.clash");
}

TEST_CASE("a clash is shown before what a stage lacks, and that again when the clash is over",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    const SamplePackage maze = addonWith("maze", R"("difficulty":"hard","auto-aim":false)");
    const SamplePackage lamp = addonWith("lamp", kPlaysEasily);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, maze, lamp});
    PlayedRun run;
    run.open(store.request());
    run.waitForRows({"walk mounted", "maze mounted with definition.clash", "lamp mounted"});
    run.report(lamp, AddonCode::OpenName);
    run.waitForRows(
        {"walk mounted", "maze mounted with definition.clash", "lamp mounted with open.name"});
    run.stop(walk);
    run.waitForRows(
        {"walk stopped package.changed", "maze mounted", "lamp mounted with definition.clash"});
    CHECK(run.addonsInPlay() == Names{"maze"});
    run.stop(maze);
    run.waitForRows({"walk stopped package.changed", "maze stopped package.changed",
                     "lamp mounted with open.name"});
    CHECK(run.addonsInPlay() == Names{"lamp"});
    run.close();
    CHECK(store.lastRunOf(lamp) == "open.name");
}

TEST_CASE("a sum that add-ons pass only together is shown and not kept in a last run",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kNoPreset, 200);
    const SamplePackage lamp = addonWith("lamp", kNoPreset, 100);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, lamp});
    PlayedRun run;
    run.open(store.request());
    run.waitForRows({"walk mounted", "lamp mounted with definition.sum"});
    CHECK(run.addonsInPlay() == Names{"walk", "lamp"});
    run.close();
    CHECK(store.lastRunOf(walk).empty());
    CHECK(store.lastRunOf(lamp).empty());
}

TEST_CASE("an add-on that passes the sum of a stage by itself keeps that in its last run",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kNoPreset, 200);
    const SamplePackage maze = addonWith("maze", kNoPreset, 100);
    const SamplePackage lamp = addonWith("lamp", kNoPreset, 300);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, maze, lamp});
    PlayedRun run;
    run.open(store.request());
    run.waitForRows(
        {"walk mounted", "maze mounted with definition.sum", "lamp mounted with definition.sum"});
    CHECK(run.addonsInPlay() == Names{"walk", "maze", "lamp"});
    run.close();
    CHECK(store.lastRunOf(walk).empty());
    CHECK(store.lastRunOf(maze).empty());
    CHECK(store.lastRunOf(lamp) == "definition.sum");
}

TEST_CASE("the sum moves to the add-on that brings it about once an earlier one is gone",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kNoPreset, 200);
    SessionStoreFixture store;
    switchOnInOrder(store,
                    {walk, addonWith("maze", kNoPreset, 100), addonWith("lamp", kNoPreset, 200)});
    PlayedRun run;
    run.open(store.request());
    run.waitForRows({"walk mounted", "maze mounted with definition.sum", "lamp mounted"});
    run.stop(walk);
    run.waitForRows(
        {"walk stopped package.changed", "maze mounted", "lamp mounted with definition.sum"});
}

TEST_CASE("only what a stage lacks is shown and kept, and the first of it stays",
          "[game][addons][play]") {
    struct Outcome {
        AddonCode code = AddonCode::End;
        std::string_view kept;
    };
    const SamplePackage walk = addonWith("walk", kNoPreset, 10);
    for (const Outcome& outcome : {Outcome{.code = AddonCode::OpenName, .kept = "open.name"},
                                   Outcome{.code = AddonCode::OpenLoad, .kept = "open.load"},
                                   Outcome{.code = AddonCode::RefusedTravel, .kept = "open.load"},
                                   Outcome{.code = AddonCode::RefusedPool, .kept = "open.load"},
                                   Outcome{.code = AddonCode::RefusedLimit, .kept = "open.load"}}) {
        CAPTURE(outcome.code);
        SessionStoreFixture store;
        switchOnInOrder(store, {walk});
        PlayedRun run;
        run.open(store.request());
        REQUIRE(run.play().waitUntilReady(kLongestTestWait));
        run.report(walk, outcome.code);
        run.report(walk, AddonCode::OpenLoad);
        run.report(walk, AddonCode::OpenName);
        run.waitForRows({"walk mounted with " + std::string(outcome.kept)});
        CHECK(run.addonsInPlay() == Names{"walk"});
        run.close();
        CHECK(store.lastRunOf(walk) == outcome.kept);
    }
}

TEST_CASE("what the folder's add-on meets is shown on its row and changes nothing in the store",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kNoPreset, 300);
    SessionStoreFixture store;
    switchOnInOrder(store, {addonWith("lamp", kAims)});
    const test::FolderSnapshot before = store.picture();
    const auto file = test::scratchDirectory("folder-in-play") / "output.txt";
    {
        const test::OutputFile output{test::error_stream::openForWriting(file)};
        REQUIRE(output != nullptr);
        PlayedRun run(folderOf(walk), output.get());
        run.open(playing(walk, store.request()));
        run.waitForRows({"lamp mounted", "walk mounted with definition.sum"});
        run.report(walk, AddonCode::OpenName);
        run.play().noteStageOpened(false);
    }
    CHECK(readTextFile(file) ==
          "evening-walk:0:0 warning definition.sum level=base:G1 found=300 limit=256\n"
          "evening-walk:0:0 warning open.name name=walker\n");
    CHECK(store.picture() == before);
}

TEST_CASE("what play finds is told once a run, however often the set is judged",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims, 10);
    const SamplePackage maze = addonWith("maze", kPlaysHard);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, addonWith("lamp", kAimsByHand), maze});
    const Names told = test::warningsWhile([&] {
        PlayedRun run;
        run.open(store.request());
        run.waitForRows({"walk mounted", "lamp mounted with definition.clash", "maze mounted"});
        const PlacementNote note{.addon = idOf(walk),
                                 .entry = "dusk",
                                 .level = "base:G1",
                                 .word = PlacementWord::Name,
                                 .placed = 0,
                                 .asked = 2};
        for (int stage = 0; stage < 2; ++stage) {
            run.report(walk, AddonCode::OpenName);
            run.play().notePlacement(note);
        }
        run.stop(maze);
        run.waitForRows({"walk mounted with open.name", "lamp mounted with definition.clash",
                         "maze stopped package.changed"});
    });
    CHECK(linesWith(told, "definition.clash kind=room-preset thing=auto-aim") == 1);
    CHECK(linesWith(told, "open.name name=walker in base:G1") == 1);
    CHECK(linesWith(told, "placed 0 of 2 by dusk in base:G1: name") == 1);
}

TEST_CASE(
    "a stage in which add-ons act counts the day of all that are mounted, also of one at rest",
    "[game][addons][play]") {
    for (const bool addOnsActHere : {true, false}) {
        CAPTURE(addOnsActHere);
        const SamplePackage walk = addonWith("walk", kAims, 10);
        const SamplePackage lamp = addonWith("lamp", kAimsByHand);
        SessionStoreFixture store;
        switchOnInOrder(store, {walk, lamp});
        PlayedRun run;
        run.open(store.request());
        run.waitForRows({"walk mounted", "lamp mounted with definition.clash"});
        run.play().noteStageOpened(addOnsActHere);
        run.close();
        const u32 day = addOnsActHere ? kToday : kSampleDay;
        CHECK(store.listedEntry(walk)->usedDay == day);
        CHECK(store.listedEntry(lamp)->usedDay == day);
    }
}

TEST_CASE("a stage that opens while nothing is in play counts no day", "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kAims);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk});
    AddonSessionFacade session;
    AddonPlayFacade play(session, std::string(kGameVersion), nullptr, nullptr);
    session.open(store.request());
    listInMode(session, StoreMode::Writer);
    play.noteStageOpened(true);
    session.close();
    CHECK(store.listedEntry(walk)->usedDay == kSampleDay);
}

TEST_CASE("a scene may ask and report while the store still mounts its add-ons",
          "[game][addons][play]") {
    const SamplePackage walk = addonWith("walk", kNoPreset, 10);
    SessionStoreFixture store;
    switchOnInOrder(store, {walk, addonWith("maze", kAims, 10), addonWith("lamp", kAimsByHand)});
    PlayedRun run;
    run.open(store.request());
    constexpr int kStages = 200;
    for (int stage = 0; stage < kStages; ++stage) {
        const SharedPlaySet set = run.play().setInPlay();
        for (const auto& addon : set->addons) {
            run.play().report({.addon = addon->id,
                               .code = AddonCode::OpenName,
                               .subject = "walker",
                               .level = "base:G1"});
        }
        run.play().noteStageOpened(true);
        std::this_thread::yield();
    }
    REQUIRE(run.play().waitUntilReady(kLongestTestWait));
    run.report(walk, AddonCode::OpenName);
    listWhen(run.session(), [](const MountedAddonList& list) {
        return wordsOf(list.rows.front()) == "walk mounted with open.name";
    });
}
