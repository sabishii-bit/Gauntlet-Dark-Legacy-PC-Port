#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreSoundnessRuleChain.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/platform/Paths.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::OpeningStops;
using test::PlannedCall;
using test::PlannedCallsBuilder;
using test::PlayersWish;
using test::StoreActPlan;
using test::StoreCallKind;
using test::StoreFolderBuilder;

namespace {

using StoreContents = void (*)(StoreFolderBuilder&);

const std::vector<test::StepComplaint> kNoComplaints;
constexpr std::string_view kPart = "incoming/00112233445566ff.part";

StoreActPlan openingPlan(StoreContents contents, const PlannedCallsBuilder& calls,
                         PlayersWish wish) {
    StoreActPlan plan;
    plan.lay = [contents](const std::filesystem::path& root) {
        std::filesystem::create_directories(test::opened::installationBeside(root));
        StoreFolderBuilder builder(root);
        contents(builder);
        builder.build();
    };
    plan.act = test::opened::openTheStore;
    plan.calls = calls.all();
    plan.open = test::opened::openTheStore;
    plan.wish = std::move(wish);
    plan.openingStops = OpeningStops::None;
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

void judgeTheRoot(PlannedCallsBuilder& calls) {
    const std::filesystem::path home = test::opened::installationBeside(
        test::HostileFolderBuilder("store-steps").path() / "store");
    calls
        .endsWith("store.root-refused", {{.kind = StoreCallKind::Look,
                                          .names = paths::genericUtf8(home / ".gdl-launcher")}})
        .goesOnAfter({{.kind = StoreCallKind::Look, .names = paths::genericUtf8(home / "addons")}})
        .endsWith("store.unwritable", {PlannedCallsBuilder::kListRoot,
                                       {.kind = StoreCallKind::Look, .names = "packages"},
                                       {.kind = StoreCallKind::Look, .names = "received"},
                                       {.kind = StoreCallKind::Look, .names = "incoming"}});
}

PlannedCallsBuilder callsUntilTheLockIsHeld() {
    PlannedCallsBuilder calls;
    judgeTheRoot(calls);
    calls.takesTheLock();
    judgeTheRoot(calls);
    return calls;
}

void keepTheEarlierList(PlannedCallsBuilder& calls) {
    calls
        .goesOnAfter({PlannedCallsBuilder::kListRoot,
                      PlannedCallsBuilder::kCompareLock,
                      PlannedCallsBuilder::kListRoot,
                      {.kind = StoreCallKind::Look, .names = "index.json.previous"}})
        .goesOnAfter(PlannedCallsBuilder::writingOf("index.json.previous"))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
}

PlannedCall listingOfArrivals() {
    return {.kind = StoreCallKind::List, .names = "incoming"};
}

void layAStoreWithLeftovers(StoreFolderBuilder& store) {
    store.switchedOn(walk())
        .tombstone(maze())
        .file("index.json.new", kHalfAList)
        .file("index.json.previous.new", kHalfAList)
        .file(kPart, "half")
        .file("notes.txt", "mine");
}

void layAListWithoutItsName(StoreFolderBuilder& store) {
    store.withoutIndex()
        .file("index.json.new", textOf({entryOf(walk(), switchOn)}))
        .package("packages", walk());
}

void layADamagedList(StoreFolderBuilder& store) {
    store.file(kIndex, kHalfAList)
        .earlierEntry(entryOf(walk(), switchOn))
        .package("packages", walk());
}

} // namespace

TEST_CASE("an opening that sweeps can stop or be refused at any step, and the next one ends it",
          "[addons][store]") {
    const std::string removed = in("packages", maze());
    PlannedCallsBuilder calls = callsUntilTheLockIsHeld();
    calls.readsTheIndex(1)
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .goesOnAfter({{.kind = StoreCallKind::Remove, .names = "index.json.new"},
                      PlannedCallsBuilder::kListRoot,
                      {.kind = StoreCallKind::Remove, .names = "index.json.previous.new"},
                      listingOfArrivals(),
                      {.kind = StoreCallKind::Remove, .names = std::string(test::kDrawnArrival)},
                      PlannedCallsBuilder::kListPackages,
                      PlannedCallsBuilder::kListReceived,
                      PlannedCallsBuilder::kCompareLock,
                      {.kind = StoreCallKind::Remove, .names = removed},
                      {.kind = StoreCallKind::FlushFolder, .names = "packages"},
                      PlannedCallsBuilder::kListPackages,
                      PlannedCallsBuilder::kListReceived})
        .tellsAfter("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .tellsAfter("store.unwritable", {PlannedCallsBuilder::kListRoot})
        .tellsAfter("store.unwritable", PlannedCallsBuilder::writingOf("index.json"))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
    keepTheEarlierList(calls);
    PlayersWish wish;
    wish.removed = {maze().fileName()};
    const test::StepReport report =
        test::StoreStepIterator::iterate(openingPlan(layAStoreWithLeftovers, calls, wish));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}

TEST_CASE("an opening that gives a written list its name can stop or be refused at any step",
          "[addons][store]") {
    PlannedCallsBuilder calls = callsUntilTheLockIsHeld();
    calls
        .endsWith(
            "store.index-unreadable",
            {PlannedCallsBuilder::kListRoot,
             {.kind = StoreCallKind::Open, .names = "index.json.new"},
             {.kind = StoreCallKind::Read, .names = "index.json.new", .tries = kTriesToTheEnd}})
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .endsWith("store.unwritable",
                  {{.kind = StoreCallKind::MoveToFreeName, .names = "index.json.new > index.json"}})
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."},
                      PlannedCallsBuilder::kListRoot,
                      listingOfArrivals(),
                      PlannedCallsBuilder::kListPackages,
                      PlannedCallsBuilder::kListReceived});
    keepTheEarlierList(calls);
    PlayersWish wish;
    wish.switchedOn = {walk().fileName()};
    const test::StepReport report =
        test::StoreStepIterator::iterate(openingPlan(layAListWithoutItsName, calls, wish));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}

TEST_CASE("an opening that builds the list anew can stop or be refused at any step",
          "[addons][store]") {
    PlannedCallsBuilder calls = callsUntilTheLockIsHeld();
    calls.readsTheIndex(6)
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .goesOnAfter({PlannedCallsBuilder::kListRoot, listingOfArrivals()})
        .endsWith("store.incomplete",
                  {PlannedCallsBuilder::kListPackages,
                   PlannedCallsBuilder::kListReceived,
                   PlannedCallsBuilder::kListRoot,
                   {.kind = StoreCallKind::Open, .names = "index.json.previous"},
                   {.kind = StoreCallKind::Read,
                    .names = "index.json.previous",
                    .tries = kTriesToTheEnd}})
        .keepsTheDamagedList()
        .publishes();
    const test::StepReport report =
        test::StoreStepIterator::iterate(openingPlan(layADamagedList, calls, {}));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}
