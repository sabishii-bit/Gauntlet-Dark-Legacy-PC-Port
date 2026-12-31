#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/ui/TextPainter.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/addons/play/RoomPresetValues.h"
#include "game/app/OwnGameServicesProxy.h"
#include "game/config/GameConfig.h"
#include "game/config/MultiplayerMode.h"
#include "game/context/GameServices.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/LevelCatalog.h"
#include "game/mechanics/MechanicCatalog.h"
#include "game/menu/SettingsMenu.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

using namespace gdl;
using namespace gdl::game;
using test::FixturePlay;
using test::StepFixture;

namespace {

constexpr RoomPresetValues kPreset{.difficulty = 2,
                                   .camera = 1,
                                   .friendlyFire = 2,
                                   .autoMelee = true,
                                   .autoActivate = false,
                                   .expandedShop = true,
                                   .autoAim = false};
constexpr RoomPresetValues kOtherPreset{.difficulty = 0,
                                        .camera = 0,
                                        .friendlyFire = 1,
                                        .autoMelee = false,
                                        .autoActivate = true,
                                        .expandedShop = false,
                                        .autoAim = true};

GameConfig chosenByHand(GameConfig config = {}) {
    config.difficulty.level = "hard";
    config.multiplayer.soloCamera = true;
    config.multiplayer.mode = MultiplayerMode::Hurt;
    config.combat.autoMelee = true;
    config.combat.autoActivateItems = false;
    config.combat.autoAim = false;
    config.game.expandedShop = true;
    return config;
}

GameServices servicesWith(const GameConfig& config) {
    GameServices services;
    services.config = &config;
    return services;
}

class OpenedSettings {
public:
    OpenedSettings(GameConfig& saved, OwnGameServicesProxy& own, const GameServices& services) {
        m_painter.setFont(&m_font, &m_texture);
        REQUIRE(m_strings.load(test::dataDirectory() / "text", "en"));
        m_settings.hook = [&saved, &own, &services](const GameConfig& next) {
            saved = next;
            own.follow(services);
        };
        m_menu.open(*services.config, &m_strings, &m_settings, m_painter, {}, {});
    }

    void flipSwitch(s32 code) {
        choose(kGameOptionsCode);
        choose(kCombatCode);
        REQUIRE(m_menu.page() == SettingsMenu::Page::Combat);
        focus(code);
        press({.right = true});
        REQUIRE(m_settings.writes == 1);
    }

private:
    static constexpr s32 kGameOptionsCode = 1;
    static constexpr s32 kCombatCode = 2;

    void focus(s32 code) {
        const auto& items = m_menu.menu().definition().items;
        for (usize row = 0; row < items.size(); ++row) {
            if (items[row].code == code) {
                m_menu.menu().focus(row);
                return;
            }
        }
        FAIL("the page has no row " << code);
    }
    void choose(s32 code) {
        focus(code);
        press({.select = true});
    }
    void press(const MenuInput& input) {
        m_menu.update(input, 1);
        m_menu.update({}, 1);
    }

    BitmapFont m_font = BitmapFont::fromGlyphs(32, 16, {});
    test::FakeTexture m_texture{64, 64};
    TextPainter m_painter;
    StringTable m_strings;
    test::FakeSettings m_settings;
    SettingsMenu m_menu;
};

std::unique_ptr<StepFixture> playedWith(const std::filesystem::path& root,
                                        const GameConfig& config) {
    return std::make_unique<StepFixture>(
        root, StepFixture::Options{.play = FixturePlay::Offline, .config = config});
}

std::vector<NativeStateDigest::Digest> digestsOfAFight(StepFixture& fixture) {
    constexpr s32 kRounds = 6;
    constexpr s32 kTurnsOfARound = 20;
    std::vector<NativeStateDigest::Digest> digests{fixture.digest()};
    fixture.enter();
    CHECK(fixture.say("spawn gru 1 3") == "Spawned 3 GRU at tier 1");
    for (s32 round = 0; round < kRounds; ++round) {
        for (s32 turn = 0; turn < kTurnsOfARound; ++turn) {
            StepFixture::Turn played;
            played.inputs.front().move = {{0, 1}, 1};
            played.inputs.front().attack = round % 2 != 0;
            fixture.play(played);
        }
        digests.push_back(fixture.digest());
    }
    return digests;
}

} // namespace

TEST_CASE("the view of the player's own games holds a preset and leaves the saved settings alone",
          "[addons][room-preset]") {
    GameConfig config;
    config.audio.musicVolume = 0.25F;
    config.multiplayer.hostDifficulty = 0;
    const GameServices saved = servicesWith(config);
    const std::string before = config.toJson();

    OwnGameServicesProxy own;
    const GameServices& view = own.open(saved, kPreset, ParentScene::None);

    CHECK(view.config != saved.config);
    CHECK(view.config->toJson() == chosenByHand(config).toJson());
    CHECK(saved.config == &config);
    CHECK(config.toJson() == before);
    const GameConfig room = *saved.config;
    CHECK(room.toJson() == before);
}

TEST_CASE("the view without a preset equals the saved settings", "[addons][room-preset]") {
    const GameConfig config = GENERATE(GameConfig{}, chosenByHand());
    OwnGameServicesProxy own;
    CHECK(own.open(servicesWith(config), {}, ParentScene::None).config->toJson() ==
          config.toJson());
}

TEST_CASE("the view gives all else that the game gives and lets go of it with the game",
          "[addons][room-preset]") {
    const GameConfig config;
    const StringTable strings;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const AssetLocator assets(test::scratchDirectory("own-game-services"));
    const LevelCatalog levels;
    const MechanicCatalog mechanics;
    GameServices saved{.config = &config,
                       .strings = &strings,
                       .sounds = &sounds,
                       .movieMixer = &mixer,
                       .assets = &assets,
                       .levels = &levels,
                       .mechanics = &mechanics,
                       .unpackedRoot = "unpacked"};
    OwnGameServicesProxy own;
    const GameServices& view = own.open(saved, kPreset, ParentScene::None);
    CHECK(view.strings == &strings);
    CHECK(view.sounds == &sounds);
    CHECK(view.movieMixer == &mixer);
    CHECK(view.assets == &assets);
    CHECK(view.levels == &levels);
    CHECK(view.mechanics == &mechanics);
    CHECK(view.unpackedRoot == saved.unpackedRoot);

    const GameConfig* const settings = view.config;
    saved.assets = nullptr;
    saved.sounds = nullptr;
    saved.movieMixer = nullptr;
    own.follow(saved);
    CHECK(view.assets == nullptr);
    CHECK(view.sounds == nullptr);
    CHECK(view.movieMixer == nullptr);
    CHECK(view.strings == &strings);
    CHECK(view.config == settings);
    CHECK(view.config->toJson() == chosenByHand().toJson());
}

TEST_CASE("a setting changed during play is saved without the preset and acts at once",
          "[addons][room-preset][settings]") {
    constexpr s32 kHealthBarsCode = 1;
    GameConfig config;
    config.difficulty.level = "easy";
    config.multiplayer.mode = MultiplayerMode::Stun;
    const GameServices saved = servicesWith(config);
    OwnGameServicesProxy own;
    const GameServices& view = own.open(saved, kPreset, ParentScene::None);
    const MultiplayerMode* const friendlyFire = &view.config->multiplayer.mode;
    GameConfig expected = config;
    expected.combat.enemyHealthBars = false;

    OpenedSettings(config, own, saved).flipSwitch(kHealthBarsCode);

    CHECK(config.toJson() == expected.toJson());
    const auto file = test::scratchDirectory("own-game-settings") / "config.json";
    config.saveFile(file);
    GameConfig loaded;
    REQUIRE(loaded.loadFile(file));
    CHECK(loaded.toJson() == expected.toJson());

    CHECK(view.config->toJson() == chosenByHand(expected).toJson());
    CHECK(friendlyFire == &view.config->multiplayer.mode);
    CHECK(*friendlyFire == MultiplayerMode::Hurt);
}

TEST_CASE("a setting that the preset holds is saved as the player chose it and acts without it",
          "[addons][room-preset][settings]") {
    constexpr s32 kAutoAimCode = 3;
    GameConfig config = chosenByHand();
    const GameServices saved = servicesWith(config);
    OwnGameServicesProxy own;
    const GameServices& view = own.open(saved, {.autoAim = false}, ParentScene::None);

    OpenedSettings(config, own, saved).flipSwitch(kAutoAimCode);

    CHECK(config.combat.autoAim);
    CHECK_FALSE(view.config->combat.autoAim);
    CHECK(own.open(saved, {}, ParentScene::None).config->combat.autoAim);
}

TEST_CASE("a preset offered while a scene is parked waits for the next game",
          "[addons][room-preset]") {
    const GameConfig config;
    const GameServices saved = servicesWith(config);
    const GameConfig first = chosenByHand();
    const auto root = test::SyntheticStageBuilder("own-game-parked").everything().root();
    OwnGameServicesProxy own;

    const GameServices& parent = own.open(saved, kPreset, ParentScene::None);
    const MultiplayerMode* const friendlyFire = &parent.config->multiplayer.mode;
    {
        const GameServices& inner = own.open(saved, kOtherPreset, ParentScene::Parked);
        CHECK(inner.config->toJson() == first.toJson());
        const auto challenge = playedWith(root, *inner.config);
        CHECK(challenge->scene().opponents().difficultyGain() == first.difficulty.gain());
        own.follow(saved);
        challenge->scene().close();
    }
    CHECK(parent.config->toJson() == first.toJson());
    CHECK(friendlyFire == &parent.config->multiplayer.mode);
    CHECK(*friendlyFire == MultiplayerMode::Hurt);

    const GameServices& next = own.open(saved, kOtherPreset, ParentScene::None);
    CHECK(next.config->difficulty.level == "easy");
    CHECK(next.config->multiplayer.mode == MultiplayerMode::Stun);
}

TEST_CASE("a game with a preset runs as one with the same settings chosen by hand",
          "[addons][room-preset][step-fixture]") {
    const bool isDifficultyAlone = GENERATE(true, false);
    CAPTURE(isDifficultyAlone);
    const RoomPresetValues offered =
        isDifficultyAlone ? RoomPresetValues{.difficulty = 2} : kPreset;
    GameConfig hard;
    hard.difficulty.level = "hard";
    const GameConfig byHand = isDifficultyAlone ? hard : chosenByHand();
    const GameConfig config;
    const auto root = test::SyntheticStageBuilder("own-game-equal").everything().root();
    OwnGameServicesProxy own;
    const GameServices& view = own.open(servicesWith(config), offered, ParentScene::None);

    const auto preset = digestsOfAFight(*playedWith(root, *view.config));
    CHECK(preset == digestsOfAFight(*playedWith(root, byHand)));
    CHECK(preset != digestsOfAFight(*playedWith(root, config)));
}

TEST_CASE("a game with friendly fire from a preset leaves the settings file byte for byte",
          "[addons][room-preset][step-fixture]") {
    GameConfig config;
    config.multiplayer.mode = MultiplayerMode::Stun;
    const auto folder = test::scratchDirectory("own-game-file");
    config.saveFile(folder / "before.json");
    const auto root = test::SyntheticStageBuilder("own-game-friendly-fire").everything().root();
    const GameServices saved = servicesWith(config);
    OwnGameServicesProxy own;

    const GameServices& view = own.open(saved, {.friendlyFire = 2}, ParentScene::None);
    REQUIRE(view.config->multiplayer.mode == MultiplayerMode::Hurt);
    digestsOfAFight(*playedWith(root, *view.config));
    saved.config->saveFile(folder / "after.json");
    CHECK(readFile(folder / "after.json") == readFile(folder / "before.json"));

    CHECK(own.open(saved, {}, ParentScene::None).config->multiplayer.mode == MultiplayerMode::Stun);
}
