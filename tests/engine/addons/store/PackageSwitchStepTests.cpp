#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageSwitchCommand.h"
#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"

#include "game/addons/RoomPresetClashStrategy.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::ListAfterwards;
using test::OpeningStops;
using test::PlannedCall;
using test::PlannedCallsBuilder;
using test::SamplePackage;
using test::StoreActEnd;
using test::StoreActPlan;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::StoreStage;

namespace {

const std::vector<test::StepComplaint> kNoComplaints;

StoreActEnd switchAfterOpening(const StoreStage& stage, const PackageSwitchRequest& request) {
    const StoreOpening opening =
        StoreOpenFacade({.fileSystem = stage.fileSystem,
                         .clock = stage.clock,
                         .game = kGame,
                         .judge = game::StoredLabelsBuilder::judgeOf("1.2.0"),
                         .patience = RefusalPatience::TriesAgain},
                        test::opened::installationBeside(stage.root))
            .open({.named = stage.root});
    if (opening.store == nullptr) {
        return {.code = std::string(AddonCodeFlyweight::row(opening.code.value()).spelling)};
    }
    const game::RoomPresetClashStrategy presets;
    const auto done = PackageSwitchCommand(*opening.store, presets).execute(request);
    StoreActEnd end{.succeeds = done.has_value(),
                    .code = "",
                    .indexInMemory = StoreIndexTextBuilder::build(opening.store->index())};
    if (!done) {
        end.code = std::visit(
            [](const auto& refusal) {
                return std::string(AddonCodeFlyweight::row(refusal.code).spelling);
            },
            done.error());
    }
    return end;
}

void layAStore(const std::filesystem::path& root) {
    static const std::string kText =
        StoreIndexTextBuilder::build(
            readingOf(textOf({entryOf(lamp(), settle), entryOf(walk(), settle),
                              entryOf(laterWalk(), receive)}))
                .index)
            .value();
    std::filesystem::create_directories(test::opened::installationBeside(root));
    StoreFolderBuilder(root)
        .file(kIndex, kText)
        .file(kEarlier, kText)
        .package("packages", lamp())
        .package("packages", walk())
        .package("received", laterWalk())
        .file("packages/notes.txt", "mine")
        .file("notes.txt", "mine")
        .build();
}

PlannedCallsBuilder& readsTheEarlierList(PlannedCallsBuilder& calls, std::string_view listing) {
    return calls.endsWith(listing, {PlannedCallsBuilder::kListRoot})
        .goesOnAfter({{.kind = StoreCallKind::Open, .names = std::string(kEarlier)},
                      {.kind = StoreCallKind::Read,
                       .names = std::string(kEarlier),
                       .tries = kTriesToTheEnd}});
}

PlannedCallsBuilder callsOfTheOpening() {
    PlannedCallsBuilder calls;
    calls.judgesTheRoot()
        .takesTheLock()
        .judgesTheRoot()
        .readsTheIndex(1)
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .goesOnAfter({PlannedCallsBuilder::kListRoot,
                      {.kind = StoreCallKind::List, .names = "incoming"},
                      PlannedCallsBuilder::kListPackages,
                      PlannedCallsBuilder::kListReceived,
                      PlannedCallsBuilder::kListRoot,
                      {.kind = StoreCallKind::Open, .names = std::string(kEarlier)},
                      {.kind = StoreCallKind::Read,
                       .names = std::string(kEarlier),
                       .tries = kTriesToTheEnd}});
    return calls;
}

PlannedCallsBuilder& changesBothLists(PlannedCallsBuilder& calls) {
    return readsTheEarlierList(calls, "store.unwritable")
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .goesOnAfter({PlannedCallsBuilder::kListRoot})
        .goesOnAfter(PlannedCallsBuilder::writingOf(kEarlier))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}})
        .publishes();
}

StoreActPlan switchPlan(const SamplePackage& package, bool enabled,
                        const PlannedCallsBuilder& calls) {
    StoreActPlan plan;
    plan.lay = layAStore;
    plan.act = [id = package.id, enabled](const StoreStage& stage) {
        return switchAfterOpening(stage, {.package = id, .enabled = enabled});
    };
    plan.calls = calls.all();
    for (PlannedCall& call : plan.calls) {
        if (call.kind == StoreCallKind::CompareLock) {
            call.refused = {.code = "store.lock-moved"};
        }
        call.refused.list =
            call.refused.succeeds ? ListAfterwards::AsAfter : ListAfterwards::AsBefore;
    }
    const auto published = std::ranges::find(plan.calls, std::string("index.json.new > index.json"),
                                             &PlannedCall::names);
    std::for_each(published, plan.calls.end(),
                  [](PlannedCall& call) { call.afterStop = ListAfterwards::AsAfter; });
    plan.open = test::opened::openTheStore;
    plan.wish = {.installed = {}, .removed = {}, .switchedOn = {package.fileName()}};
    plan.openingStops = OpeningStops::None;
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

} // namespace

TEST_CASE("a change of versions that stops or is refused at any step leaves one of them on",
          "[addons][store]") {
    const std::string file = in("received", laterWalk());
    PlannedCallsBuilder calls = callsOfTheOpening();
    calls
        .endsWith("package.unreadable",
                  {{.kind = StoreCallKind::List, .names = "received", .tries = kTriesToTheEnd}})
        .endsWith("package.unreadable", PlannedCallsBuilder::hashOf(file));
    changesBothLists(calls);
    const test::StepReport report =
        test::StoreStepIterator::iterate(switchPlan(laterWalk(), true, calls));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}

TEST_CASE("a switch-off that stops or is refused at any step leaves the add-on on or off for good",
          "[addons][store]") {
    PlannedCallsBuilder calls = callsOfTheOpening();
    changesBothLists(calls);
    const test::StepReport report =
        test::StoreStepIterator::iterate(switchPlan(walk(), false, calls));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}
