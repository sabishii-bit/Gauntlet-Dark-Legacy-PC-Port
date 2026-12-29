#pragma once

#include "engine/addons/package/HostilePackageBuilder.h"

namespace gdl::test {

class MutationBaseFactory {
public:
    static HostilePackage smallest();
    static HostilePackage everyKind();
    static HostilePackage twoDefinitions();
    static HostilePackage longDefinitions();
};

} // namespace gdl::test
