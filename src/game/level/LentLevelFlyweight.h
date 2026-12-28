#pragma once
#include <filesystem>
#include <map>

#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"

#include "game/level/LevelCatalog.h"

namespace gdl::game {
class LentLevelFlyweight {
public:
    const WorldData* data(const std::filesystem::path& root, const LevelRef& level);
    const WorldLayout* layout(const std::filesystem::path& root, const LevelRef& level);
    void clear();

private:
    std::map<std::filesystem::path, WorldData> m_data;
    std::map<std::filesystem::path, WorldLayout> m_layouts;
};
}
