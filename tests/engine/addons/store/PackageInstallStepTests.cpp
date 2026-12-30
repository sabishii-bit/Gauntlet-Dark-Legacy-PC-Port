#include <algorithm>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageInstallCommand.h"
#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/platform/Paths.h"

#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::ListAfterwards;
using test::OpeningStops;
using test::PlannedCall;
using test::PlannedCallsBuilder;
using test::StoreActEnd;
using test::StoreActPlan;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::StoreStage;

namespace {

const std::vector<test::StepComplaint> kNoComplaints;
constexpr std::string_view kSourceName = "arriving.gwad";
constexpr usize kReadsOfAJudgement = 2;

StoreMeans meansOf(const StoreStage& stage) {
    return {.fileSystem = stage.fileSystem,
            .clock = stage.clock,
            .game = kGame,
            .judge = game::StoredLabelsBuilder::judgeOf("1.2.0"),
            .patience = RefusalPatience::TriesAgain};
}

StoreActEnd openWhatIsThere(const StoreStage& stage) {
    const StoreOpening opening =
        StoreOpenFacade(meansOf(stage), test::opened::installationBeside(stage.root))
            .open({.named = stage.root});
    return {.succeeds = opening.mode == StoreMode::Writer || opening.mode == StoreMode::Empty,
            .code = ""};
}

class ArrivingPackage {
public:
    ArrivingPackage() : m_scratch("package-install-source") {
        m_scratch.file(kSourceName, std::string(cave().bytes.begin(), cave().bytes.end()));
    }

    std::filesystem::path path() const { return m_scratch.path() / kSourceName; }
    std::string name() const { return paths::genericUtf8(path()); }

private:
    test::HostileFolderBuilder m_scratch;
};

StoreActPlan installPlan(const ArrivingPackage& arriving, test::StoreLayout lay,
                         const PlannedCallsBuilder& calls) {
    StoreActPlan plan;
    plan.lay = [lay = std::move(lay)](const std::filesystem::path& root) {
        std::filesystem::create_directories(test::opened::installationBeside(root));
        lay(root);
    };
    plan.act = [source = arriving.path()](const StoreStage& stage) -> StoreActEnd {
        const auto done =
            PackageInstallCommand(meansOf(stage), test::opened::installationBeside(stage.root))
                .execute({.source = source, .store = stage.root});
        return {.succeeds = done.has_value(),
                .code =
                    done ? ""
                         : std::string(AddonCodeFlyweight::row(done.error().reason.code).spelling)};
    };
    plan.calls = calls.all();
    for (PlannedCall& call : plan.calls) {
        if (call.kind == StoreCallKind::CompareLock) {
            call.refused = {.code = "store.lock-moved"};
        }
        call.refused.list =
            call.refused.succeeds ? ListAfterwards::AsAfter : ListAfterwards::AsBefore;
    }
    const auto moved =
        std::ranges::find(plan.calls, StoreCallKind::MoveToFreeName, &PlannedCall::kind);
    std::for_each(moved, plan.calls.end(),
                  [](PlannedCall& call) { call.afterStop = ListAfterwards::AsAfter; });
    plan.open = openWhatIsThere;
    plan.openingStops = OpeningStops::None;
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

void opensTheSource(PlannedCallsBuilder& calls, const std::string& source) {
    calls.judgesTheRoot().endsWith("file.unreadable",
                                   {{.kind = StoreCallKind::Look, .names = source},
                                    {.kind = StoreCallKind::Open, .names = source}});
}

void copiesAndJudges(PlannedCallsBuilder& calls, const std::string& source) {
    const std::string copy(test::kDrawnArrival);
    calls.endsWith("store.unwritable", {{.kind = StoreCallKind::Create, .names = copy}})
        .endsWith("file.unreadable",
                  {{.kind = StoreCallKind::Read, .names = source, .tries = kTriesToTheEnd}})
        .endsWith("store.unwritable", {{.kind = StoreCallKind::Write, .names = copy}})
        .goesOnAfter({{.kind = StoreCallKind::Open, .names = source, .tries = 1}})
        .endsWith("store.unwritable", {{.kind = StoreCallKind::Flush, .names = copy},
                                       {.kind = StoreCallKind::Close, .names = copy},
                                       {.kind = StoreCallKind::Open, .names = copy}});
    for (usize read = 0; read < kReadsOfAJudgement; ++read) {
        calls.endsWith("store.unwritable",
                       {{.kind = StoreCallKind::Read, .names = copy, .tries = kTriesToTheEnd}});
    }
    calls.endsWith("store.unwritable",
                   {{.kind = StoreCallKind::Look, .names = in("packages", cave())},
                    {.kind = StoreCallKind::Look, .names = in("received", cave())}});
}

void takesItsPlace(PlannedCallsBuilder& calls) {
    calls.endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .endsWith("store.unwritable",
                  {{.kind = StoreCallKind::MoveToFreeName,
                    .names = std::format("{} > {}", test::kDrawnArrival, in("packages", cave()))}})
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "packages"}});
}

void layAStore(const std::filesystem::path& root) {
    static const std::string kText =
        StoreIndexTextBuilder::build(
            readingOf(textOf({entryOf(walk(), settle), entryOf(lamp(), receive)})).index)
            .value();
    StoreFolderBuilder(root)
        .file(kIndex, kText)
        .package("packages", walk())
        .package("received", lamp())
        .file("packages/notes.txt", "mine")
        .file("notes.txt", "mine")
        .build();
}

void layNothing(const std::filesystem::path& /*root*/) {}

} // namespace

TEST_CASE("an install that stops or is refused at any step leaves the store as it was or whole",
          "[addons][store]") {
    const ArrivingPackage arriving;
    PlannedCallsBuilder calls;
    opensTheSource(calls, arriving.name());
    calls
        .goesOnAfter({{.kind = StoreCallKind::Look, .names = "."},
                      {.kind = StoreCallKind::Look, .names = "."},
                      {.kind = StoreCallKind::AskFreeBytes, .names = "."}})
        .judgesTheRoot()
        .takesTheLock()
        .judgesTheRoot()
        .readsTheIndex(1)
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .goesOnAfter({PlannedCallsBuilder::kListRoot,
                      {.kind = StoreCallKind::List, .names = "incoming"},
                      PlannedCallsBuilder::kListPackages,
                      PlannedCallsBuilder::kListReceived})
        .keepsTheEarlierList()
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .endsWith("store.unwritable", {{.kind = StoreCallKind::Look, .names = "packages"},
                                       {.kind = StoreCallKind::Look, .names = "received"},
                                       {.kind = StoreCallKind::Look, .names = "incoming"}});
    copiesAndJudges(calls, arriving.name());
    calls.publishes();
    takesItsPlace(calls);
    const test::StepReport report =
        test::StoreStepIterator::iterate(installPlan(arriving, layAStore, calls));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}

TEST_CASE("a first install that stops or is refused at any step is finished by the next one",
          "[addons][store]") {
    const ArrivingPackage arriving;
    PlannedCallsBuilder calls;
    opensTheSource(calls, arriving.name());
    const std::string around = paths::genericUtf8(test::HostileFolderBuilder("store-steps").path());
    calls.endsWith("store.source-inside", {{.kind = StoreCallKind::Look, .names = "."}})
        .goesOnAfter({{.kind = StoreCallKind::Look, .names = "."},
                      {.kind = StoreCallKind::AskFreeBytes, .names = around}})
        .endsWith("store.unwritable", {{.kind = StoreCallKind::MakeFolder, .names = "."}})
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = around}})
        .judgesTheRoot()
        .takesTheLock()
        .judgesTheRoot()
        .endsWith("store.index-unreadable", {PlannedCallsBuilder::kListRoot})
        .goesOnAfter({PlannedCallsBuilder::kListPackages, PlannedCallsBuilder::kListReceived})
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .goesOnAfter({PlannedCallsBuilder::kListRoot,
                      {.kind = StoreCallKind::List, .names = "incoming"},
                      PlannedCallsBuilder::kListPackages,
                      PlannedCallsBuilder::kListReceived})
        .endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock});
    for (const std::string folder : {"packages", "received", "incoming"}) {
        calls.endsWith("store.unwritable", {{.kind = StoreCallKind::Look, .names = folder},
                                            {.kind = StoreCallKind::MakeFolder, .names = folder}});
    }
    calls.goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
    copiesAndJudges(calls, arriving.name());
    calls.endsWith("store.lock-moved", {PlannedCallsBuilder::kCompareLock})
        .endsWith("store.unwritable", {PlannedCallsBuilder::kListRoot,
                                       {.kind = StoreCallKind::Look, .names = "index.json"}})
        .endsWith("store.unwritable", PlannedCallsBuilder::writingOf("index.json"))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
    takesItsPlace(calls);
    const test::StepReport report =
        test::StoreStepIterator::iterate(installPlan(arriving, layNothing, calls));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}
