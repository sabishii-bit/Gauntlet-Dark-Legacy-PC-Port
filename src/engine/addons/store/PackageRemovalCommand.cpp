#include "engine/addons/store/PackageRemovalCommand.h"

#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EarlierGenerationProxy.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RemovedFileCommand.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Expected.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

Expected<RemovedPackage, PackageRemovalRefusal>
PackageRemovalCommand::execute(std::string_view package) const {
    const EntryPlace place = StoreEntryWordAdapter::fromPackageId(m_store.index().entries, package);
    if (!place) {
        return Unexpected(PackageRemovalRefusal(place.error()));
    }
    StoreIndexMemento wanted = m_store.index();
    StoreEntry& entry = wanted.entries.at(*place);
    entry.enabled = false;
    entry.removing = true;
    RemovedPackage done{.id = entry.id};
    std::optional<PublishRefusal> refusal = strikeEarlier(entry);
    if (!refusal) {
        refusal = m_store.publish(std::move(wanted));
    }
    if (refusal) {
        return Unexpected(PackageRemovalRefusal(*refusal));
    }
    if (isFileGone(*place)) {
        dropEntry(*place);
    } else {
        done.note = Finding{.code = AddonCode::StoreLeftover};
    }
    return done;
}

std::optional<PublishRefusal> PackageRemovalCommand::strikeEarlier(const StoreEntry& entry) const {
    const EarlierGenerationProxy earlier(m_store.folder(), m_store.means().retries(),
                                         m_store.lock(), m_store.means().game);
    return earlier.strike(StoredNameAdapter::packageName(entry.addon, entry.id));
}

bool PackageRemovalCommand::isFileGone(usize place) const {
    const RemovedFileCommand deletion(m_store.folder(), m_store.means().retries(), m_store.lock());
    return deletion.execute(m_store.index().entries.at(place), m_store.index(),
                            StoreFolderIterator::list(m_store.folder()));
}

void PackageRemovalCommand::dropEntry(usize place) const {
    StoreIndexMemento wanted = m_store.index();
    wanted.entries.erase(wanted.entries.begin() + static_cast<std::ptrdiff_t>(place));
    if (const std::optional<PublishRefusal> refusal = m_store.publish(std::move(wanted))) {
        log::warn("The entry of a removed add-on leaves the list at the next opening ({}, {}).",
                  AddonCodeFlyweight::row(refusal->code).spelling,
                  refusal->refusal.value_or(SystemRefusal{}).number);
    }
}

} // namespace gdl
