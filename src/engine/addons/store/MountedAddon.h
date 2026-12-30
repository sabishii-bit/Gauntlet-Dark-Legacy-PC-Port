#pragma once

#include <memory>
#include <string>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/PackagePartProxy.h"
#include "engine/core/Types.h"

namespace gdl {

enum class AddonOrigin : u8 { File, Room, Folder };

struct MountedAddon {
    PackageId id;
    std::string addon;
    AddonOrigin origin = AddonOrigin::File;
    std::shared_ptr<const AcceptedPackage> package;
    std::vector<s32> settingValues;
    std::shared_ptr<PackagePartReader> parts;
};

} // namespace gdl
