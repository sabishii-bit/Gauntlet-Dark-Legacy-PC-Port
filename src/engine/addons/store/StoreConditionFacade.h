#pragma once

#include <filesystem>
#include <optional>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class StoreCondition : u8 { None, Sound, Damaged, Newer, Unreadable, NotLocal };

struct StoreView {
    StoreCondition condition = StoreCondition::None;
    std::optional<AddonCode> code;
    std::optional<SystemRefusal> refusal;
    std::optional<VersionNumbers> neededGame;
    bool lockHeld = false;
    bool writable = true;
    StoreIndexMemento index;
    usize untaken = 0;
};

class StoreConditionFacade {
public:
    StoreConditionFacade(StoreFileSystem& fileSystem, StoreClock& clock,
                         std::filesystem::path installation, const VersionNumbers& game,
                         RefusalPatience patience = kSystemRefusalPatience);

    Expected<StoreView, StoreRootRefusal>
    view(const std::optional<std::filesystem::path>& named = std::nullopt) const;

private:
    IndexLoading load(const StoreFolderFacade& folder) const;

    StoreFileSystem& m_fileSystem;
    StoreClock& m_clock;
    std::filesystem::path m_installation;
    VersionNumbers m_game;
    RefusalPatience m_patience;
};

} // namespace gdl
