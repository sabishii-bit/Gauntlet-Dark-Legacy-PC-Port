#include <string>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/platform/Input.h"

#include "game/config/ControlProfiles.h"
#include "game/config/GameConfig.h"
#include "game/config/MultiplayerMode.h"
#include "game/online/LivePresentation.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** The settings with every value a player may change for themselves during an online game set
 * apart from the defaults, and nothing else: four players' own controls among them. */
GameConfig playerChoices() {
    GameConfig local;
    local.audio.masterVolume = 0.5f;
    local.audio.musicVolume = 0.25f;
    local.audio.effectsVolume = 0.75f;
    local.audio.movieVolume = 0.125f;
    local.audio.stereo = false;
    local.audio.soundtracks["darkLegacy"] = "legendsN64";
    local.display.hudStyle = "legendsDreamcast";
    local.display.shopStyle = "legendsN64";
    local.display.titleBackdrop = "legendsDreamcast";
    local.display.bloom = true;
    local.display.depthOfField = true;
    local.display.ambientOcclusion = true;
    local.combat.enemyHealthBars = false;
    local.camera.compass = true;
    local.game.autoSave = true;
    local.menu.shopSell = {Key::Z};
    local.menu.padShopSell = {PadButton::LeftBumper};
    local.play.attack = {Key::P};
    local.play.padAttack = {PadButton::RightBumper};
    local.play.keyboardMagicGestures = true;
    for (usize player = 0; player < local.controls.size(); ++player) {
        PlayerControlConfig& own = local.controls[player];
        own.customized = true;
        own.device = player == 0 ? "keyboard" : "none";
        own.rumble = false;
        own.scheme = KeyboardScheme::Robotron;
        own.menu.padShopExit = {PadButton::Back};
        own.play.usePotion = {player == 0 ? Key::Num1 : Key::Num2};
    }
    return local;
}

/** The settings with every value the room or the start of the game fixes set apart from the
 * defaults: the room's rules, the host's contract, the tick rate, the language, and this
 * machine's own values that no player changes in a game. */
GameConfig roomValues() {
    GameConfig room;
    room.difficulty.level = "hard";
    room.multiplayer.mode = MultiplayerMode::Hurt;
    room.multiplayer.soloCamera = true;
    room.game.mechanics["rage"] = true;
    room.combat.autoMelee = true;
    room.combat.autoActivateItems = false;
    room.combat.autoAim = false;
    room.game.expandedShop = true;
    room.timing.tickRate = 60;
    room.timing.gameplayFrameRate = 120;
    room.text.language = "de";
    room.camera.horizontalFovDegrees = 97.0f;
    room.display.windowWidth = 1920;
    room.display.windowHeight = 1080;
    room.display.vsync = false;
    room.save.slots = 12;
    return room;
}
} // namespace

TEST_CASE("an online game takes every setting a player may change for themselves, the four "
          "players' controls among them",
          "[online][live-settings]") {
    const GameConfig local = playerChoices();
    GameConfig shown;
    followLivePresentation(shown, local);
    CHECK(shown.display.hudStyle == "legendsDreamcast");
    CHECK(shown.audio.soundtrackFor("darkLegacy") == "legendsN64");
    CHECK(shown.camera.compass);
    CHECK_FALSE(shown.combat.enemyHealthBars);
    CHECK(shown.controls[3].play.usePotion == std::vector{Key::Num2});
    // The two differed only in what is the player's own: now they differ in nothing.
    CHECK(shown.toJson() == local.toJson());
}

TEST_CASE("an online game keeps the room's rules, the host's contract, the tick rate and the "
          "language as the game started",
          "[online][live-settings]") {
    GameConfig shown = roomValues();
    const std::string started = shown.toJson();
    // The player's settings name other rules and another language, and a player's own
    // choices besides.
    GameConfig local = playerChoices();
    local.difficulty.level = "easy";
    local.multiplayer.mode = MultiplayerMode::Stun;
    local.game.mechanics["rage"] = false;
    local.text.language = "fr";
    followLivePresentation(shown, local);
    CHECK(shown.difficulty.level == "hard");
    CHECK(shown.multiplayer.mode == MultiplayerMode::Hurt);
    CHECK(shown.multiplayer.soloCamera);
    CHECK(shown.game.mechanics.at("rage"));
    CHECK(shown.combat.autoMelee);
    CHECK_FALSE(shown.combat.autoActivateItems);
    CHECK_FALSE(shown.combat.autoAim);
    CHECK(shown.game.expandedShop);
    CHECK(shown.timing.tickRate == 60);
    CHECK(shown.text.language == "de");
    // Taking the defaults back leaves the game exactly as it started.
    followLivePresentation(shown, GameConfig{});
    CHECK(shown.toJson() == started);
}
