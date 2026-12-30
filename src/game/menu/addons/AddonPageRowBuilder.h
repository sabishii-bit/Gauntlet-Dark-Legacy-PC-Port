#pragma once

#include "engine/addons/store/MountedAddonList.h"

#include "game/menu/addons/AddonPageContent.h"

namespace gdl::game {

class AddonPageRowBuilder {
public:
    static AddonPageContent contentOf(const MountedAddonList* list);
};

} // namespace gdl::game
