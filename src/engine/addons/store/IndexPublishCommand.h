#pragma once

#include <optional>
#include <string_view>

#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"

namespace gdl {

class IndexPublishCommand {
public:
    IndexPublishCommand(const StoreFolderFacade& folder, RefusalRetryStrategy retries,
                        const HeldStoreLock& lock, const VersionNumbers& game) noexcept;

    std::optional<PublishRefusal> execute(StoreIndexMemento wanted,
                                          StoreIndexMemento& published) const;

private:
    bool readsBackAs(std::string_view text, const StoreIndexMemento& wanted) const;

    DurablePublishCommand m_publish;
    const HeldStoreLock& m_lock;
    VersionNumbers m_game;
};

} // namespace gdl
