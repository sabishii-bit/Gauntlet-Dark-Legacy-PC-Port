#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <nlohmann/json.hpp>

#include "engine/core/Types.h"

#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/addons/play/RoomPresetValues.h"
#include "game/addons/stage/RoomPresetConfigDecorator.h"
#include "game/config/GameConfig.h"
#include "game/config/MultiplayerMode.h"

using namespace gdl;
using namespace gdl::game;

namespace {

using Json = nlohmann::json;

struct HeldSetting {
    RoomPresetValues preset;
    std::string place;
    Json value;
};

void addWords(std::vector<HeldSetting>& settings, std::optional<u8> RoomPresetValues::*field,
              std::string_view place, std::span<const std::string_view> words) {
    u8 number = 0;
    for (const std::string_view word : words) {
        RoomPresetValues preset;
        preset.*field = number++;
        settings.push_back({.preset = preset, .place = std::string(place), .value = word});
    }
}

std::vector<HeldSetting> everySettingAlone() {
    std::vector<HeldSetting> settings{
        {.preset = {.camera = 0}, .place = "/game/soloCamera", .value = false},
        {.preset = {.camera = 1}, .place = "/game/soloCamera", .value = true}};
    addWords(settings, &RoomPresetValues::difficulty, "/game/difficulty",
             KnownWordFlyweight::kDifficulties);
    addWords(settings, &RoomPresetValues::friendlyFire, "/game/multiplayer",
             KnownWordFlyweight::kFriendlyFires);
    for (const bool on : {false, true}) {
        settings.push_back(
            {.preset = {.autoMelee = on}, .place = "/game/combat/autoMelee", .value = on});
        settings.push_back({.preset = {.autoActivate = on},
                            .place = "/game/combat/autoActivateItems",
                            .value = on});
        settings.push_back(
            {.preset = {.expandedShop = on}, .place = "/game/expandedShop", .value = on});
        settings.push_back(
            {.preset = {.autoAim = on}, .place = "/game/combat/autoAim", .value = on});
    }
    return settings;
}

GameConfig contrarySettings() {
    GameConfig config;
    config.difficulty.level = "easy";
    config.multiplayer = {.mode = MultiplayerMode::Hurt,
                          .soloCamera = true,
                          .hostDifficulty = 2,
                          .hostFriendlyFire = MultiplayerMode::Stun};
    config.combat = {
        .autoMelee = true, .enemyHealthBars = false, .autoActivateItems = false, .autoAim = false};
    config.game.expandedShop = true;
    config.game.autoSave = true;
    config.game.mechanics["rage"] = true;
    config.camera.compass = true;
    config.audio.musicVolume = 0.25F;
    config.audio.soundtracks["darkLegacy"] = "legends";
    return config;
}

Json asJson(const GameConfig& config) {
    return Json::parse(config.toJson());
}

} // namespace

TEST_CASE("a room preset replaces the one setting it names", "[addons][room-preset]") {
    const GameConfig saved = GENERATE(GameConfig{}, contrarySettings());
    const Json before = asJson(saved);
    for (const HeldSetting& setting : everySettingAlone()) {
        CAPTURE(setting.place, setting.value.dump());
        const Json after = asJson(RoomPresetConfigDecorator::decorate(saved, setting.preset));

        const Json::json_pointer place(setting.place);
        CHECK(after.at(place) == setting.value);
        Json expected = before;
        expected.at(place) = setting.value;
        CHECK(after == expected);
        CHECK(asJson(saved) == before);
    }
}

TEST_CASE("a room preset without a setting leaves every setting as it is",
          "[addons][room-preset]") {
    const GameConfig saved = GENERATE(GameConfig{}, contrarySettings());
    CHECK(RoomPresetConfigDecorator::decorate(saved, {}).toJson() == saved.toJson());
}

TEST_CASE("a room preset replaces all seven settings at once", "[addons][room-preset]") {
    const RoomPresetValues preset{.difficulty = 2,
                                  .camera = 0,
                                  .friendlyFire = 1,
                                  .autoMelee = false,
                                  .autoActivate = true,
                                  .expandedShop = false,
                                  .autoAim = true};
    GameConfig expected = contrarySettings();
    expected.difficulty.level = "hard";
    expected.multiplayer.soloCamera = false;
    expected.multiplayer.mode = MultiplayerMode::Stun;
    expected.combat.autoMelee = false;
    expected.combat.autoActivateItems = true;
    expected.game.expandedShop = false;
    expected.combat.autoAim = true;

    const GameConfig config = RoomPresetConfigDecorator::decorate(contrarySettings(), preset);
    CHECK(config.toJson() == expected.toJson());
}
