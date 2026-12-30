#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"

namespace gdl {

enum class AddonRowState : u8 { Pending, Mounted, LeftOut, Stopped };

struct AddonRow {
    PackageId id;
    std::string addon;
    PackageClass packageClass = PackageClass::Local;
    std::vector<std::string> kinds;
    SaveEffect saveEffect = SaveEffect::None;
    AddonRowState state = AddonRowState::Pending;
    std::optional<std::string> code = std::nullopt;
    std::optional<std::string> note = std::nullopt;
    std::shared_ptr<const MountedAddon> mounted = nullptr;

    bool operator==(const AddonRow&) const = default;
};

struct MountedAddonList {
    std::optional<StoreMode> mode = std::nullopt;
    std::optional<std::string> modeCode = std::nullopt;
    bool settled = false;
    std::vector<AddonRow> rows;

    bool operator==(const MountedAddonList&) const = default;
};

} // namespace gdl
