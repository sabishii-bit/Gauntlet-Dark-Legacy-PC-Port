#pragma once

#include <span>
#include <string>
#include <vector>

#include "engine/addons/package/PackageRefusal.h"

namespace gdl::test {

class ToldRefusalAdapter {
public:
    static std::string told(const PackageRefusal& refusal);
    static std::vector<std::string> told(std::span<const PackageRefusal> refusals);
};

} // namespace gdl::test
