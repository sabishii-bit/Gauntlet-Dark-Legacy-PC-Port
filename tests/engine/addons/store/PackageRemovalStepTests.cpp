#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageRemovalCommand.h"
#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"

#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::ListAfterwards;
using test::PlannedCall;
using test::PlannedCallsBuilder;
using test::StoreActEnd;
using test::StoreActPlan;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::StoreStage;

namespace {

const std::vector<test::StepComplaint> kNoComplaints;

StoreActEnd removeTheMaze(const StoreStage& stage) {
    const StoreOpening opening =
        StoreOpenFacade({.fileSystem = stage.fileSystem,
                         .clock = stage.clock,
                         .game = kGame,
                         .judge = game::StoredLabelsBuilder::judgeOf("1.2.0"),
                         .patience = RefusalPatience::TriesAgain},
                        test::opened::installationBeside(stage.root))
            .open({.named = stage.root});
    if (opening.store == nullptr) {
        return {.code = opening.code ? std::string(AddonCodeFlyweight::row(*opening.code).spelling)
                                     : ""};
    }
    const auto done = PackageRemovalCommand(*opening.store).execute(maze().id);
    StoreActEnd end{.succeeds = done.has_value(),
                    .code = "",
                    .indexInMemory = StoreIndexTextBuilder::build(opening.store->index())};
    if (!done) {
        const auto* const refusal = std::get_if<PublishRefusal>(&done.error());
        end.code = refusal == nullptr
                       ? "store.unknown-package"
                       : std::string(AddonCodeFlyweight::row(refusal->code).spelling);
    } else if (done->note) {
        end.code = AddonCodeFlyweight::row(done->note->code).spelling;
    }
    return end;
}

void opensTheStore(PlannedCallsBuilder& calls) {
    calls.judgesTheRoot()
        .takesTheLock()
        .judgesTheRoot()
        .readsTheIndex(1)
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .goesOnAfter({PlannedCallsBuilder::kListRoot,
                      {.kind = StoreCallKind::List, .names = "incoming"},
                      PlannedCallsBuilder::kListPackages,
                      PlannedCallsBuilder::kListReceived})
        .keepsTheEarlierList();
}

void strikesTheEarlierList(PlannedCallsBuilder& calls) {
    calls.endsWith("store.unwritable", {PlannedCallsBuilder::kListRoot})
        .goesOnAfter(
            {{.kind = StoreCallKind::Open, .names = "index.json.previous"},
             {.kind = StoreCallKind::Read, .names = "index.json.previous", .tries = kTriesToTheEnd},
             PlannedCallsBuilder::kCompareLock,
             PlannedCallsBuilder::kListRoot})
        .goesOnAfter(PlannedCallsBuilder::writingOf("index.json.previous"))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
}

void deletesTheFile(PlannedCallsBuilder& calls) {
    calls
        .tellsAfter("store.leftover",
                    {PlannedCallsBuilder::kListPackages,
                     PlannedCallsBuilder::kListReceived,
                     PlannedCallsBuilder::kCompareLock,
                     {.kind = StoreCallKind::Remove, .names = in("packages", maze())}})
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "packages"}});
}

void dropsTheEntry(PlannedCallsBuilder& calls) {
    calls.tellsAfter("", {PlannedCallsBuilder::kCompareLock, PlannedCallsBuilder::kListRoot})
        .tellsAfter("", PlannedCallsBuilder::writingOf("index.json"))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
}

void layAStore(const std::filesystem::path& root) {
    std::filesystem::create_directories(test::opened::installationBeside(root));
    StoreFolderBuilder(root)
        .switchedOn(walk())
        .entry(entryOf(maze(), settle))
        .package("packages", maze())
        .received(lamp())
        .file("packages/notes.txt", "mine")
        .file("notes.txt", "mine")
        .build();
}

StoreActPlan removalPlan() {
    StoreActPlan plan;
    plan.lay = layAStore;
    plan.act = removeTheMaze;
    PlannedCallsBuilder calls;
    opensTheStore(calls);
    strikesTheEarlierList(calls);
    calls.publishes();
    deletesTheFile(calls);
    dropsTheEntry(calls);
    plan.calls = calls.all();
    const auto listingOfTheOther = std::ranges::find_last(
        plan.calls, PlannedCallsBuilder::kListReceived.names, &PlannedCall::names);
    listingOfTheOther.front().refused.endsTheAct = false;
    const auto published =
        std::ranges::find(plan.calls, "index.json.new > index.json", &PlannedCall::names);
    std::for_each(plan.calls.begin(), published, [](PlannedCall& call) {
        if (call.kind == StoreCallKind::CompareLock) {
            call.refused = {.code = "store.lock-moved"};
        }
    });
    for (PlannedCall& call : plan.calls) {
        call.refused.list =
            call.refused.succeeds ? ListAfterwards::AsAfter : ListAfterwards::AsBefore;
    }
    std::for_each(published, plan.calls.end(),
                  [](PlannedCall& call) { call.afterStop = ListAfterwards::AsAfter; });
    plan.open = test::opened::openTheStore;
    plan.wish.removed = {maze().fileName()};
    plan.canBeRepeated = false;
    plan.openingStops = test::OpeningStops::None;
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

} // namespace

TEST_CASE("a removal that stops or is refused at any step leaves the add-on whole or gone",
          "[addons][store]") {
    const StoreActPlan plan = removalPlan();
    const test::StepReport report = test::StoreStepIterator::iterate(plan);
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * plan.calls.size());
}
