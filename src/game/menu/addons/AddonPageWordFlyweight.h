#pragma once

#include <span>
#include <string_view>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/core/Types.h"

#include "game/menu/addons/AddonPageContent.h"

namespace gdl::game {

enum class AddonPageWord : u8 {
    Title,
    Pending,
    Mounted,
    LeftOut,
    Stopped,
    Contents,
    StageListKind,
    RoomPresetKind,
    UsualSaves,
    NoneOn,
    Loading,
    Waiting,
    Unavailable,
    Back,
    NotLoadedCount
};

struct AddonPageWordRow {
    AddonPageWord word;
    std::string_view id;
    usize longest;
    usize placeholders;
};

class AddonPageWordFlyweight {
public:
    static std::span<const AddonPageWordRow> rows();
    static const AddonPageWordRow& row(AddonPageWord word);
    static const AddonPageWordRow& of(AddonRowState state);
    static const AddonPageWordRow& of(AddonPageKind kind);
    static const AddonPageWordRow& of(AddonPageSaves saves);
    static const AddonPageWordRow& of(AddonPageLine line);
};

} // namespace gdl::game
