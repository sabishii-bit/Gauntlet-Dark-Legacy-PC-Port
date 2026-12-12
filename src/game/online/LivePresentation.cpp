#include "game/online/LivePresentation.h"

#include "game/config/GameConfig.h"

namespace gdl::game {

void followLivePresentation(GameConfig& shown, const GameConfig& local) {
    shown.audio = local.audio;
    shown.display.hudStyle = local.display.hudStyle;
    shown.display.shopStyle = local.display.shopStyle;
    shown.display.titleBackdrop = local.display.titleBackdrop;
    shown.display.bloom = local.display.bloom;
    shown.display.depthOfField = local.display.depthOfField;
    shown.display.ambientOcclusion = local.display.ambientOcclusion;
    shown.combat.enemyHealthBars = local.combat.enemyHealthBars;
    shown.camera.compass = local.camera.compass;
    shown.game.autoSave = local.game.autoSave;
    // The online shop reads its Sell, Exit and sideways trades through these.
    shown.menu = local.menu;
    shown.play = local.play;
    shown.controls = local.controls;
}

} // namespace gdl::game
