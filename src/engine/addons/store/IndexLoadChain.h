#pragma once

#include <optional>
#include <string>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class IndexStanding : u8 {
    Sound,
    Empty,
    Lost,
    Damaged,
    Newer,
    Unreadable,
    NotLocal,
    NameTaken
};

enum class PendingIndex : u8 { None, IsTheIndex, Stale, LeftAlone };

struct IndexLoading {
    IndexStanding standing = IndexStanding::Unreadable;
    PendingIndex pending = PendingIndex::LeftAlone;
    IndexReading reading;
    std::string text;
    std::optional<SystemRefusal> refusal;

    std::optional<AddonCode> code() const noexcept;
};

class IndexLoadChain {
public:
    IndexLoadChain(const StoreFolderFacade& folder, StoreClock& clock, const VersionNumbers& game,
                   RefusalPatience patience = kSystemRefusalPatience) noexcept;

    IndexLoading load() const;
    FileChange putPendingInPlace() const;

private:
    struct NamedFile {
        FileLook found;
        std::string text;
        IndexReading reading;
    };

    IndexLoading loadOnce() const;
    IndexLoading loadWithoutIndex(const FolderLook& root) const;
    NamedFile read(IndexFile file, const FileLook& listed) const;
    NamedFile readWhole(IndexFile file) const;
    bool isNameTaken(const FolderLook& root) const;
    bool holdsPackages() const;
    static IndexLoading loadingOf(NamedFile file);

    const StoreFolderFacade& m_folder;
    StoreClock& m_clock;
    RefusalRetryStrategy m_retries;
    VersionNumbers m_game;
};

} // namespace gdl
