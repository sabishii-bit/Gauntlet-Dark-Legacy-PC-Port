#pragma once

#include <string>
#include <string_view>

#include "engine/addons/lane/LaneTail.h"

namespace gdl::test {

class LaneTailFormatBuilder {
public:
    static std::string build(std::string_view body, const LaneTail& tail);
    static bool spells(std::string_view line, const LaneTail& tail);
};

} // namespace gdl::test
