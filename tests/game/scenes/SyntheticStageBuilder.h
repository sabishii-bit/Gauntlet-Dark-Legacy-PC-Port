#pragma once

#include <filesystem>
#include <string_view>

#include "game/level/LevelCatalog.h"

namespace gdl::test {

class SyntheticStageBuilder {
public:
    static constexpr std::string_view kStage = "TEST";

    explicit SyntheticStageBuilder(std::string_view scratchName, std::string_view stage = kStage);
    SyntheticStageBuilder& level(bool floor = true);
    SyntheticStageBuilder& hudArt();
    SyntheticStageBuilder& weapons();
    SyntheticStageBuilder& powerups();
    SyntheticStageBuilder& grunt();
    SyntheticStageBuilder& everything();
    SyntheticStageBuilder& realm();
    const std::filesystem::path& root() const { return m_root; }
    static game::LevelRef levelRef();
    static game::LevelRef levelRef(std::string_view name);

private:
    std::filesystem::path m_root;
    game::LevelRef m_stage;
};

} // namespace gdl::test
