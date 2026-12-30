#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class PublishedFile : u8 { CurrentIndex, EarlierIndex, DamagedIndex };

enum class PublishStep : u8 {
    BuildText,
    ReadBack,
    CompareLock,
    ListRoot,
    LookAtName,
    ClearPending,
    CreatePending,
    Write,
    Flush,
    Close,
    Replace,
    MakeFolder
};

struct PublishRefusal {
    AddonCode code = AddonCode::StoreUnwritable;
    PublishStep step = PublishStep::BuildText;
    std::optional<SystemRefusal> refusal = std::nullopt;
    std::optional<u64> textBytes = std::nullopt;

    bool operator==(const PublishRefusal&) const = default;
};

class DurablePublishCommand {
public:
    DurablePublishCommand(const StoreFolderFacade& folder, RefusalRetryStrategy retries,
                          PublishedFile file) noexcept;

    std::optional<PublishRefusal> execute(std::string_view text) const;

private:
    std::optional<PublishRefusal> clearNames() const;
    std::optional<PublishRefusal> replacePublished() const;
    static std::optional<PublishRefusal> writeWhole(std::unique_ptr<WritableStoreFile> file,
                                                    std::span<const u8> bytes);

    const StoreFolderFacade& m_folder;
    RefusalRetryStrategy m_retries;
    PublishedFile m_file;
};

} // namespace gdl
