#include "game/addons/stage/RoomPresetConfigDecorator.h"

#include <string_view>

#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/config/MultiplayerMode.h"

namespace gdl::game {

namespace {

constexpr std::string_view kSoloCameraWord = "solo";

} // namespace

GameConfig RoomPresetConfigDecorator::decorate(const GameConfig& saved,
                                               const RoomPresetValues& preset) {
    GameConfig config = saved;
    if (preset.difficulty.has_value()) {
        config.difficulty.level = DifficultyConfig::kNames.at(*preset.difficulty);
    }
    if (preset.camera.has_value()) {
        config.multiplayer.soloCamera =
            KnownWordFlyweight::kCameras.at(*preset.camera) == kSoloCameraWord;
    }
    if (preset.friendlyFire.has_value()) {
        config.multiplayer.mode = static_cast<MultiplayerMode>(*preset.friendlyFire);
    }
    config.combat.autoMelee = preset.autoMelee.value_or(saved.combat.autoMelee);
    config.combat.autoActivateItems = preset.autoActivate.value_or(saved.combat.autoActivateItems);
    config.combat.autoAim = preset.autoAim.value_or(saved.combat.autoAim);
    config.game.expandedShop = preset.expandedShop.value_or(saved.game.expandedShop);
    return config;
}

} // namespace gdl::game
