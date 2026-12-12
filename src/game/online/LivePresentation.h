#pragma once

#include "game/config/GameConfig.h"

namespace gdl::game {

/**
 * Copies onto `shown`, the configuration an online game's scenes read, what each player may
 * change for themselves during the game, from `local`, this machine's settings as saved: the
 * audio, the HUD, results and shop and main menu looks, bloom, depth of field and ambient
 * occlusion, enemy health bars, the compass, Auto Save, and every player's menu and play
 * bindings. Each is this machine's alone and none is digested: the scenes only draw, sound and
 * save with them, and the bindings only read this machine's devices.
 *
 * Everything else keeps the value the game started with: the room's rules (difficulty, friendly
 * fire, camera, mechanics), the host's contract (Auto Melee, Auto Activate Items, Auto Aim and
 * Expanded Shop), the tick rate and the language the room agreed its text in.
 */
void followLivePresentation(GameConfig& shown, const GameConfig& local);

} // namespace gdl::game
