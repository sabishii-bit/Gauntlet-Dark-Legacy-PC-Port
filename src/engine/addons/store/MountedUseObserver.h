#pragma once

#include <memory>

#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/PackageJudge.h"

namespace gdl {

class MountedUseObserver {
public:
    virtual ~MountedUseObserver() = default;

    virtual void begin() = 0;
    virtual bool wants(const MountedAddon& mounted) const = 0;
    virtual JudgedPackage read(PackageSource& source, const MountedAddon& mounted) = 0;
    virtual void takeList(std::shared_ptr<const MountedAddonList> list) = 0;
};

} // namespace gdl
