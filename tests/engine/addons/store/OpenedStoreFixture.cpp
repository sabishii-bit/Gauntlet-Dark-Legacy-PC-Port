#include "engine/addons/store/OpenedStoreFixture.h"

#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/platform/FileLockAdapter.h"

#include "game/addons/StoredLabelsBuilder.h"

namespace gdl::test::opened {

std::filesystem::path installationBeside(const std::filesystem::path& root) {
    return root.parent_path() / "home";
}

StoreActEnd openTheStore(const StoreStage& stage) {
    const StoreOpenFacade facade({.fileSystem = stage.fileSystem,
                                  .clock = stage.clock,
                                  .game = recovered::kGame,
                                  .judge = game::StoredLabelsBuilder::judgeOf("1.2.0"),
                                  .patience = RefusalPatience::TriesAgain},
                                 installationBeside(stage.root));
    const StoreOpening opening = facade.open({.named = stage.root});
    return {.succeeds = opening.mode == StoreMode::Writer,
            .code =
                opening.code ? std::string(AddonCodeFlyweight::row(*opening.code).spelling) : ""};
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
