#include "game/menu/addons/AddonPageEntryStrategy.h"

#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreMode.h"

namespace gdl::game {

bool AddonPageEntryStrategy::offersPage(const MountedAddonList* list) {
    if (list == nullptr) {
        return false;
    }
    return !list->rows.empty() || (list->mode.has_value() && list->mode != StoreMode::Empty);
}

} // namespace gdl::game
