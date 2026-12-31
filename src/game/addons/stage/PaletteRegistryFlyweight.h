#pragma once

#include <optional>
#include <string>

#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/PaletteKindRow.h"
#include "game/critters/CombatantKind.h"

namespace gdl::game {

struct PaletteThing {
    GamePaletteKind kind = GamePaletteKind::Enemy;
    std::string name{kNoText};
    s32 enemyKind = -1;
    bool brood = false;
    CombatantKind greatOne = CombatantKind::Unknown;
    std::string form{kNoText};
    std::optional<std::string> lender = std::nullopt;

    bool operator==(const PaletteThing& other) const = default;
};

class PaletteRegistryFlyweight {
public:
    static std::optional<PaletteThing> thingOf(const PaletteEntry& entry,
                                               const PackageManifest& manifest);
};

} // namespace gdl::game
