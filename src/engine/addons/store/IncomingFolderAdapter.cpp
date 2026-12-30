#include "engine/addons/store/IncomingFolderAdapter.h"

#include <optional>
#include <utility>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

IncomingFolderAdapter::IncomingFolderAdapter(StoreFolderFacade folder, RefusalRetryStrategy retries)
    : m_folder(std::move(folder)), m_retries(retries) {}

ArrivalFileCreation IncomingFolderAdapter::create() const {
    ArrivalFileCreation arrival;
    arrival.change.outcome = FileChangeOutcome::NameTaken;
    for (usize draw = 0; draw < StoreLimits::kMostArrivalDraws &&
                         arrival.change.outcome == FileChangeOutcome::NameTaken;
         ++draw) {
        arrival.name = m_folder.drawArrivalName();
        StoreFileCreation created = m_retries.run([&] { return m_folder.create(arrival.name); });
        arrival.change = created.change;
        arrival.file = std::move(created.file);
    }
    return arrival;
}

IncomingSweep IncomingFolderAdapter::sweep() const {
    const FolderLook listing = m_folder.list(StoreFolder::Incoming);
    IncomingSweep sweep{.refusal = listing.folder.refusal};
    for (const ListedName& listed : listing.names) {
        const std::optional<ArrivalName> name =
            StoredNameAdapter::arrivalNameFrom(FileNameTextAdapter::utf8Of(listed.name));
        if (!name.has_value() || listed.look.presence != FilePresence::File) {
            continue;
        }
        const FileChange removed = m_retries.run([&] { return m_folder.remove(*name); });
        if (removed.isDone()) {
            ++sweep.deleted;
        } else if (removed.outcome == FileChangeOutcome::Refused) {
            ++sweep.left;
            sweep.refusal = removed.refusal;
        }
    }
    return sweep;
}

} // namespace gdl
