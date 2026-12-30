#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/PackageMountBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"

namespace gdl {

struct AddonFromAFolder {
    std::shared_ptr<const MountedAddon> mounted;
    std::vector<std::string> kinds;
};

enum class StopOutcome : u8 { Dropped, Listed, ListedAndNoted };

class RunOutcomeBuilder {
public:
    explicit RunOutcomeBuilder(std::optional<AddonFromAFolder> played = std::nullopt);

    std::shared_ptr<const MountedAddonList> list() const noexcept;

    void takeMode(StoreMode mode, std::optional<AddonCode> code = std::nullopt);
    void takePlan(const MountPlan& plan, std::span<StoreEntry> entries);
    void takeMount(PackageMount mount, StoreEntry& entry);
    StopOutcome takeStop(const PackageId& id, AddonCode code, std::span<StoreEntry> entries);
    StopOutcome takeNote(const PackageId& id, AddonCode code, std::span<StoreEntry> entries);
    void showNote(const PackageId& id, std::optional<AddonCode> code);

private:
    StoreEntry* entryToNote(const PackageId& id, std::span<StoreEntry> entries) const;
    void replaceList(MountedAddonList next);

    std::shared_ptr<const MountedAddonList> m_list;
    std::optional<PackageId> m_playedFromAFolder;
    bool m_planned = false;
};

} // namespace gdl
