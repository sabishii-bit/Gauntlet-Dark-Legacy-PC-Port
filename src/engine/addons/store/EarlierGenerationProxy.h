#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

namespace gdl {

struct OpenedIndex {
    std::string_view text;
    IndexVerdict verdict = IndexVerdict::Unreadable;
    usize dropped = 0;
    usize restored = 0;
    usize adopted = 0;

    bool neededNoHelp() const noexcept;
};

class EarlierGenerationProxy {
public:
    EarlierGenerationProxy(const StoreFolderFacade& folder, RefusalRetryStrategy retries,
                           const HeldStoreLock& lock, const VersionNumbers& game) noexcept;

    std::optional<std::vector<StoreEntry>> provenEntries(u32 today) const;

    void keep(const OpenedIndex& opened) const;
    std::optional<PublishRefusal> strike(const StoredPackageName& package) const;
    std::optional<PublishRefusal> switchOff(const StoredPackageName& package) const;

private:
    struct EarlierText {
        std::optional<std::string> bytes = std::nullopt;
        std::optional<PublishRefusal> refusal = std::nullopt;
    };
    using EntryEdit = bool (*)(std::vector<StoreEntry>& entries, const StoredPackageName& package);

    EarlierText read() const;
    std::optional<PublishRefusal> publish(std::string_view text) const;
    std::optional<PublishRefusal> rewrite(EntryEdit edit, const StoredPackageName& package) const;
    std::optional<PublishRefusal> removeInstead(const PublishRefusal& reason) const;

    const StoreFolderFacade& m_folder;
    RefusalRetryStrategy m_retries;
    DurablePublishCommand m_publish;
    const HeldStoreLock& m_lock;
    VersionNumbers m_game;
};

} // namespace gdl
