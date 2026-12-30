#pragma once

#include <optional>
#include <string_view>
#include <variant>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

struct PackageSwitchRequest {
    std::string_view package;
    bool enabled = false;
};

struct SwitchedPackage {
    PackageId id;
    bool changed = false;
    std::optional<PackageId> switchedOff = std::nullopt;

    bool operator==(const SwitchedPackage&) const = default;
};

using PackageSwitchRefusal =
    std::variant<EntryWordRefusal, PackageRefusal, EnableConflict, PublishRefusal>;

class PackageSwitchCommand {
public:
    PackageSwitchCommand(OpenStore& store, const EnableConflictStrategy& conflicts) noexcept;

    Expected<SwitchedPackage, PackageSwitchRefusal>
    execute(const PackageSwitchRequest& request) const;

private:
    Expected<SwitchedPackage, PackageSwitchRefusal> switchOn(usize place) const;
    Expected<SwitchedPackage, PackageSwitchRefusal> switchOff(usize place) const;
    Expected<StoreEntry, PackageRefusal> prove(const StoreEntry& entry) const;
    std::optional<EnableConflict> firstConflict(const StoreIndexMemento& wanted, usize place) const;
    std::optional<PublishRefusal> switchOffEarlier(const StoreEntry& entry) const;

    OpenStore& m_store;
    const EnableConflictStrategy& m_conflicts;
};

} // namespace gdl
