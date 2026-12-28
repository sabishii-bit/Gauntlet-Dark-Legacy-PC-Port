#include "game/level/LentLevelFlyweight.h"

#include <utility>

namespace gdl::game {
namespace {
template <class Loaded>
const Loaded* lend(std::map<std::filesystem::path, Loaded>& kept,
                   const std::filesystem::path& source) {
    if (const auto found = kept.find(source); found != kept.end()) {
        return &found->second;
    }
    Loaded loaded;
    if (!loaded.load(source)) {
        return nullptr;
    }
    return &kept.emplace(source, std::move(loaded)).first->second;
}
}

const WorldData* LentLevelFlyweight::data(const std::filesystem::path& root,
                                          const LevelRef& level) {
    return lend(m_data, root / level.worldDataFile());
}

const WorldLayout* LentLevelFlyweight::layout(const std::filesystem::path& root,
                                              const LevelRef& level) {
    return lend(m_layouts, root / level.directory);
}

void LentLevelFlyweight::clear() {
    m_data.clear();
    m_layouts.clear();
}
}
