#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/core/Types.h"

namespace gdl::game {

enum class AddonPageKind : u8 { StageList, RoomPreset };

enum class AddonPageSaves : u8 { AsUsual };

enum class AddonPageLine : u8 { Loading, Waiting, Unavailable, NoneOn };

struct AddonPageRunLine {
    AddonPageLine line = AddonPageLine::NoneOn;
    std::optional<std::string> code = std::nullopt;

    bool operator==(const AddonPageRunLine&) const = default;
};

struct AddonPageRow {
    std::string addon;
    AddonRowState state = AddonRowState::Pending;
    std::vector<AddonPageKind> kinds;
    std::optional<AddonPageSaves> saves = std::nullopt;
    std::optional<std::string> code = std::nullopt;
    bool needsAttention = false;

    bool operator==(const AddonPageRow&) const = default;
};

struct AddonPageContent {
    std::vector<AddonPageRunLine> lines;
    std::vector<AddonPageRow> rows;
    usize notLoaded = 0;

    bool operator==(const AddonPageContent&) const = default;
};

} // namespace gdl::game
