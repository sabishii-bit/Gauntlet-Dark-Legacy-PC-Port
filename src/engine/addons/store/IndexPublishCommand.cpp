#include "engine/addons/store/IndexPublishCommand.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"

namespace gdl {

IndexPublishCommand::IndexPublishCommand(const StoreFolderFacade& folder,
                                         RefusalRetryStrategy retries, const HeldStoreLock& lock,
                                         const VersionNumbers& game) noexcept
    : m_publish(folder, retries, PublishedFile::CurrentIndex), m_lock(lock), m_game(game) {}

std::optional<PublishRefusal> IndexPublishCommand::execute(StoreIndexMemento wanted,
                                                           StoreIndexMemento& published) const {
    const std::optional<std::string> text = StoreIndexTextBuilder::build(wanted);
    if (!text) {
        return PublishRefusal{.code = AddonCode::StoreUnpublishable,
                              .step = PublishStep::BuildText};
    }
    if (text->size() > StoreLimits::kMostIndexBytes) {
        return PublishRefusal{.code = AddonCode::StoreFull,
                              .step = PublishStep::BuildText,
                              .textBytes = text->size()};
    }
    if (!readsBackAs(*text, wanted)) {
        return PublishRefusal{.code = AddonCode::StoreUnpublishable, .step = PublishStep::ReadBack};
    }
    if (!m_lock.isStillAtItsName()) {
        return PublishRefusal{.code = AddonCode::StoreLockMoved, .step = PublishStep::CompareLock};
    }
    std::optional<PublishRefusal> refusal = m_publish.execute(*text);
    if (!refusal) {
        published = std::move(wanted);
    }
    return refusal;
}

bool IndexPublishCommand::readsBackAs(std::string_view text,
                                      const StoreIndexMemento& wanted) const {
    const IndexReading reading =
        StoreIndexReadBuilder::build(text, m_game, StoreLimits::kLatestDay);
    return reading.verdict == IndexVerdict::Sound && reading.index == wanted;
}

} // namespace gdl
