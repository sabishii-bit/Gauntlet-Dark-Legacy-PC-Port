#pragma once

#include <string>
#include <string_view>

#include "game/online/StageOpeningBuilder.h"

namespace gdl::test {
class StageOpeningJsonAdapter {
public:
    using Opening = game::StageOpeningBuilder::Opening;
    static std::string encode(const game::LevelCatalog& catalog, const Opening& opening);
    static Opening decode(const game::LevelCatalog& catalog, std::string_view bytes);
};
}
