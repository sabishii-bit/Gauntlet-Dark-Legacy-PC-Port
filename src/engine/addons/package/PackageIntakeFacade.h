#pragma once

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"

namespace gdl {

class PackageIntakeFacade {
public:
    static IntakeResult read(const IntakeRequest& request);
};

} // namespace gdl
