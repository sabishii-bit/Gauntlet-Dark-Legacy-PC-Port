#pragma once

#include "engine/addons/store/MountedAddonList.h"

namespace gdl::game {

class AddonPageEntryStrategy {
public:
    static bool offersPage(const MountedAddonList* list);
};

} // namespace gdl::game
