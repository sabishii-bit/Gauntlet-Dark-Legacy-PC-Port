#include "engine/addons/store/StoreConditionFacade.h"

#include <filesystem>
#include <optional>
#include <utility>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/FolderRuleChain.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"

namespace gdl {

namespace {

bool isSomebodyElsesFolder(AddonCode code) {
    return code == AddonCode::StoreRootRefused || code == AddonCode::StoreNotAStore;
}

StoreView viewOfUnreachableRoot(const StoreRootRefusal& refusal) {
    StoreView view;
    view.condition = StoreCondition::Unreadable;
    view.code = refusal.code;
    view.refusal = refusal.refusal;
    view.writable = false;
    return view;
}

StoreCondition conditionOf(const IndexLoading& loading) {
    switch (loading.standing) {
    case IndexStanding::Sound:
        return loading.reading.dropped == 0 ? StoreCondition::Sound : StoreCondition::Damaged;
    case IndexStanding::Empty: return StoreCondition::Sound;
    case IndexStanding::Lost:
    case IndexStanding::Damaged: return StoreCondition::Damaged;
    case IndexStanding::Newer: return StoreCondition::Newer;
    case IndexStanding::NotLocal: return StoreCondition::NotLocal;
    case IndexStanding::Unreadable:
    case IndexStanding::NameTaken: break;
    }
    return StoreCondition::Unreadable;
}

StoreView viewOf(IndexLoading loading) {
    StoreView view;
    view.condition = conditionOf(loading);
    view.code =
        view.condition == StoreCondition::Damaged ? AddonCode::StoreDamaged : loading.code();
    view.refusal = loading.refusal;
    view.neededGame = loading.reading.neededGame;
    view.index = std::move(loading.reading.index);
    return view;
}

usize countUntaken(const StoreFolderFacade& folder, const StoreView& view) {
    return view.condition == StoreCondition::Sound
               ? FolderRuleChain::reconcile(StoreFolderIterator::list(folder), view.index).untaken
               : 0;
}

} // namespace

StoreConditionFacade::StoreConditionFacade(StoreFileSystem& fileSystem, StoreClock& clock,
                                           std::filesystem::path installation,
                                           const VersionNumbers& game, RefusalPatience patience)
    : m_fileSystem(fileSystem), m_clock(clock), m_installation(std::move(installation)),
      m_game(game), m_patience(patience) {}

Expected<StoreView, StoreRootRefusal>
StoreConditionFacade::view(const std::optional<std::filesystem::path>& named) const {
    const Expected<StoreRoot, StoreRootRefusal> root =
        StoreRootRuleChain(m_fileSystem, m_installation).judge(named);
    if (!root) {
        if (isSomebodyElsesFolder(root.error().code)) {
            return Unexpected(root.error());
        }
        return viewOfUnreachableRoot(root.error());
    }
    if (!root->exists) {
        return StoreView{};
    }
    const StoreFolderFacade folder(m_fileSystem, root->folder);
    StoreView view = viewOf(load(folder));
    view.untaken = countUntaken(folder, view);
    const FileLockProbe lock = folder.probeLock();
    view.lockHeld = lock.held;
    view.writable = lock.writable;
    return view;
}

IndexLoading StoreConditionFacade::load(const StoreFolderFacade& folder) const {
    const IndexLoadChain chain(folder, m_clock, m_game, m_patience);
    IndexLoading loading = chain.load();
    if (loading.standing != IndexStanding::Lost) {
        return loading;
    }
    return m_clock.wait(StoreLimits::kIndexRereadPause) == StoreWait::Passed ? chain.load()
                                                                             : IndexLoading{};
}

} // namespace gdl
