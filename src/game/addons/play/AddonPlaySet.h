#pragma once

#include <memory>
#include <string>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/MountedAddon.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/RoomPresetValues.h"

namespace gdl::game {

struct PlayableAddon {
    PackageId id;
    std::string addon;
    AddonOrigin origin = AddonOrigin::File;
    std::shared_ptr<const AcceptedPackage> package;
    std::vector<StageList> stageLists;
};

struct AddonPlaySet {
    std::vector<std::shared_ptr<const PlayableAddon>> addons;
    RoomPresetValues preset;
};

} // namespace gdl::game
