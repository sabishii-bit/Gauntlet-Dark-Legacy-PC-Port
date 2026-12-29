#pragma once

#include <span>
#include <string>
#include <vector>

#include "engine/addons/Finding.h"

namespace gdl::test {

class ToldFindingAdapter {
public:
    static std::string told(const Finding& finding);
    static std::vector<std::string> told(std::span<const Finding> findings);
};

} // namespace gdl::test
