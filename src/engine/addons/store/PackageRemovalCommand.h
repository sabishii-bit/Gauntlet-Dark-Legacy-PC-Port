#pragma once

#include <optional>
#include <string_view>
#include <variant>

#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

struct RemovedPackage {
    PackageId id;
    std::optional<Finding> note = std::nullopt;

    bool operator==(const RemovedPackage&) const = default;
};

using PackageRemovalRefusal = std::variant<EntryWordRefusal, PublishRefusal>;

class PackageRemovalCommand {
public:
    explicit PackageRemovalCommand(OpenStore& store) noexcept : m_store(store) {}

    Expected<RemovedPackage, PackageRemovalRefusal> execute(std::string_view package) const;

private:
    std::optional<PublishRefusal> strikeEarlier(const StoreEntry& entry) const;
    bool isFileGone(usize place) const;
    void dropEntry(usize place) const;

    OpenStore& m_store;
};

} // namespace gdl
