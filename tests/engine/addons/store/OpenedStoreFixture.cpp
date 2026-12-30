#include "engine/addons/store/OpenedStoreFixture.h"

#include <algorithm>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/platform/FileLockAdapter.h"

#include "game/addons/StoredLabelsBuilder.h"

namespace gdl::test::opened {

namespace {

constexpr std::string_view kNamingOfTheList = "index.json.new > index.json";

StoreOpening openingOf(const StoreStage& stage) {
    return StoreOpenFacade({.fileSystem = stage.fileSystem,
                            .clock = stage.clock,
                            .game = recovered::kGame,
                            .judge = game::StoredLabelsBuilder::judgeOf("1.2.0"),
                            .patience = RefusalPatience::TriesAgain},
                           installationBeside(stage.root))
        .open({.named = stage.root});
}

std::string codeOf(const StoreOpening& opening) {
    return opening.code ? std::string(AddonCodeFlyweight::row(*opening.code).spelling) : "";
}

} // namespace

std::filesystem::path installationBeside(const std::filesystem::path& root) {
    return root.parent_path() / "home";
}

StoreActEnd openTheStore(const StoreStage& stage) {
    const StoreOpening opening = openingOf(stage);
    return {.succeeds = opening.mode == StoreMode::Writer, .code = codeOf(opening)};
}

StoreAct inTheOpenStore(ActInTheStore act) {
    return [act = std::move(act)](const StoreStage& stage) -> StoreActEnd {
        const StoreOpening opening = openingOf(stage);
        if (opening.store == nullptr) {
            return {.succeeds = false, .code = codeOf(opening)};
        }
        StoreActEnd end = act(*opening.store);
        end.indexInMemory = StoreIndexTextBuilder::build(opening.store->index());
        return end;
    };
}

StoreActPlan planOfOnePublish(StoreLayout lay, ActInTheStore act, std::vector<PlannedCall> calls) {
    StoreActPlan plan;
    plan.lay = [lay = std::move(lay)](const std::filesystem::path& root) {
        std::filesystem::create_directories(installationBeside(root));
        lay(root);
    };
    plan.act = inTheOpenStore(std::move(act));
    plan.calls = std::move(calls);
    for (PlannedCall& call : plan.calls) {
        if (call.kind == StoreCallKind::CompareLock) {
            call.refused = {.code = "store.lock-moved"};
        }
        call.refused.list =
            call.refused.succeeds ? ListAfterwards::AsAfter : ListAfterwards::AsBefore;
    }
    const auto named = std::ranges::find(plan.calls, kNamingOfTheList, &PlannedCall::names);
    std::for_each(named, plan.calls.end(),
                  [](PlannedCall& call) { call.afterStop = ListAfterwards::AsAfter; });
    plan.open = openTheStore;
    plan.openingStops = OpeningStops::None;
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

OpenedStoreFixture::OpenedStoreFixture(std::string_view name) : RecoveredStoreFixture(name) {
    scratch().folder("home");
}

StoreMeans OpenedStoreFixture::means() {
    return {.fileSystem = disk(),
            .clock = clock(),
            .game = recovered::kGame,
            .judge = judge().judge,
            .patience = RefusalPatience::TriesAgain};
}

StoreOpening OpenedStoreFixture::open(StoreOpenRequest request, const std::stop_token& stop) {
    if (!std::filesystem::exists(root())) {
        builder().build();
    }
    request.named = root();
    return StoreOpenFacade(means(), installationBeside(root())).open(request, stop);
}

bool OpenedStoreFixture::isLockFree() const {
    return !FileLockAdapter::probe(root() / "lock").held;
}

bool OpenedStoreFixture::opensUnchanged() {
    const FolderSnapshot before = picture();
    const StoreOpening again = open();
    return again.mode == StoreMode::Writer && !again.code && !again.note && picture() == before;
}

} // namespace gdl::test::opened
