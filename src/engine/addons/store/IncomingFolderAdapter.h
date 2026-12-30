#pragma once

#include <memory>
#include <optional>

#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

struct ArrivalFileCreation {
    FileChange change;
    ArrivalName name;
    std::unique_ptr<WritableStoreFile> file = nullptr;
};

struct IncomingSweep {
    usize deleted = 0;
    usize left = 0;
    std::optional<SystemRefusal> refusal = std::nullopt;

    bool operator==(const IncomingSweep&) const = default;
};

class IncomingFolderAdapter {
public:
    IncomingFolderAdapter(StoreFolderFacade folder, RefusalRetryStrategy retries);

    ArrivalFileCreation create() const;
    IncomingSweep sweep() const;

private:
    StoreFolderFacade m_folder;
    RefusalRetryStrategy m_retries;
};

} // namespace gdl
