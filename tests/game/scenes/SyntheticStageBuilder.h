#pragma once

#include <filesystem>
#include <string_view>

#include "game/level/LevelCatalog.h"

namespace gdl::test {

class SyntheticStageBuilder {
public:
    explicit SyntheticStageBuilder(std::string_view scratchName);
    SyntheticStageBuilder& level(bool floor = true);
    SyntheticStageBuilder& hudArt();
    SyntheticStageBuilder& weapons();
    SyntheticStageBuilder& powerups();
    SyntheticStageBuilder& grunt();
    SyntheticStageBuilder& everything();
    const std::filesystem::path& root() const { return m_root; }
    static game::LevelRef levelRef();

private:
    std::filesystem::path m_root;
};

} // namespace gdl::test
