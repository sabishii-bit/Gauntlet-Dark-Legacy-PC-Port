#pragma once

#include <string>

#include "engine/addons/Finding.h"

namespace gdl::game {

class FindingLineBuilder {
public:
    static std::string build(const Finding& finding);
};

} // namespace gdl::game
