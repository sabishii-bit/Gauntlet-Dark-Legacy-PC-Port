#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"

#include "DrawStreamDigest.h"
#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "LogCapture.h"
#include "TestSupport.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/menu/AddonPageStage.h"
#include "game/menu/SettingsMenu.h"
#include "game/menu/addons/AddonPageLayout.h"
#include "game/scenes/TitleScene.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using gdl::test::addon_page::CountingDevice;
using gdl::test::addon_page::kFrameHeight;
using gdl::test::addon_page::kFrameWidth;
using gdl::test::addon_page::listOf;
using gdl::test::addon_page::numberedRows;

constexpr MenuInput kSelect{.select = true};
constexpr MenuInput kBack{.back = true};
constexpr MenuInput kDown{.down = true};
constexpr usize kMoreThanAWindow = 7;

struct TitleStage {
    std::filesystem::path root =
        test::assetOrSkip("TITLE/textures.ngc").parent_path().parent_path();
    GameConfig config;
    test::FakeSettings settings;
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    GameServices services;
    TitleScene scene;

    TitleStage() { test::assetOrSkip("audio/COMMON.vbk"); }

    void open(RenderDevice& device) {
        config.display.virtualWidth = 640;
        config.display.virtualHeight = 480;
        settings.addonList = listOf(numberedRows(kMoreThanAWindow));
        services.config = &config;
        services.sounds = &player;
        services.unpackedRoot = root;
        REQUIRE(scene.open(device, services, &settings));
        scene.step(1, {.start = true});
        scene.step(1, kDown);
        scene.step(1, kSelect);
        REQUIRE(scene.optionsOpen());
    }

    s32 selectedCode() const {
        const OptionMenu& menu = scene.settings().menu();
        return menu.definition().items.at(static_cast<usize>(menu.selection())).code;
    }

    void moveToTheAddons() {
        scene.step(1, {.up = true});
        REQUIRE(selectedCode() == SettingsMenu::kAddonsCode);
    }

    usize soundsOf(const MenuInput& input) {
        const usize before = player.voiceCount();
        scene.step(1, input);
        return player.voiceCount() - before;
    }

    void render(RenderDevice& device, const Mat4& projection) {
        scene.render(device, projection, kFrameWidth, kFrameHeight);
    }
};

MenuInput pressedAt(Vec2 place, const Mat4& projection) {
    const Mat4 canvas =
        makeVirtualScreenTransform(projection, AddonPageLayout::kCanvasWidth,
                                   AddonPageLayout::kCanvasHeight, kFrameWidth, kFrameHeight);
    const Vec4 clip = canvas * Vec4{place, 0.5f, 1.0f};
    return {.pointer = (Vec2{clip} / clip.w + Vec2{1.0f}) / 2.0f,
            .pointerNormalized = true,
            .pointerPressed = true};
}

} // namespace

TEST_CASE("the title opens the page of add-ons over its options and comes back to their row",
          "[game][title][addon-page][assets]") {
    test::FakeRenderDevice device;
    TitleStage stage;
    stage.open(device);
    stage.scene.step(1, kSelect);
    CHECK(stage.scene.settings().page() != SettingsMenu::Page::Root);
    CHECK_FALSE(stage.scene.addonPageOpen());
    stage.scene.step(1, kBack);
    REQUIRE(stage.scene.settings().page() == SettingsMenu::Page::Root);
    stage.moveToTheAddons();
    CHECK(stage.soundsOf(kSelect) == 1);
    REQUIRE(stage.scene.addonPageOpen());
    CHECK(stage.scene.optionsOpen());

    CHECK(stage.soundsOf({}) == 0);
    CHECK(stage.soundsOf(kDown) == 1);
    CHECK(stage.soundsOf(kDown) == 0);
    CHECK(stage.scene.step(TitleScene::kIdleTicks * 2, {}) == TitleOutcome::Running);
    CHECK(stage.scene.idleTicks() == TitleScene::kIdleTicks);
    REQUIRE(stage.scene.addonPageOpen());
    CHECK(stage.selectedCode() == SettingsMenu::kAddonsCode);

    CHECK(stage.soundsOf(kBack) == 0);
    CHECK_FALSE(stage.scene.addonPageOpen());
    CHECK(stage.scene.optionsOpen());
    CHECK_FALSE(stage.scene.settings().menu().closing());
    CHECK(stage.selectedCode() == SettingsMenu::kAddonsCode);
    CHECK(stage.settings.writes == 0);
    stage.scene.step(1, kSelect);
    CHECK(stage.scene.addonPageOpen());
}

TEST_CASE("the page of add-ons stands before everything that the title draws",
          "[game][title][addon-page][assets]") {
    test::FakeRenderDevice device;
    TitleStage stage;
    stage.open(device);
    stage.moveToTheAddons();
    const Mat4 projection = makeScreenProjection(kFrameWidth, kFrameHeight);
    device.draws.clear();
    stage.render(device, projection);
    const auto options = std::exchange(device.draws, {});
    stage.scene.step(0, kSelect);
    stage.scene.step(0, {});
    REQUIRE(stage.scene.addonPageOpen());
    stage.render(device, projection);
    REQUIRE(device.draws.size() > options.size());
    CHECK(test::drawStreamDigest(std::span(device.draws).first(options.size())) ==
          test::drawStreamDigest(options));
    const test::RecordedDraw& dimming = device.draws.at(options.size());
    CHECK(dimming.texture == &device.whiteTexture());
}

TEST_CASE("a click reaches the page of add-ons where the page draws its button",
          "[game][title][mouse][addon-page][assets]") {
    test::FakeRenderDevice device;
    TitleStage stage;
    stage.open(device);
    stage.moveToTheAddons();
    stage.scene.step(1, kSelect);
    REQUIRE(stage.scene.addonPageOpen());
    const Mat4 projection = makeLetterboxProjection(kFrameWidth, kFrameHeight, 1920.0f, 1080.0f);
    stage.render(device, projection);
    const Rect button = AddonPageLayout::kButtonArea;
    stage.scene.step(1, pressedAt({button.x + 2.0f, button.y - 2.0f}, projection));
    CHECK(stage.scene.addonPageOpen());
    stage.scene.step(1, pressedAt({button.x + 2.0f, button.y + 2.0f}, projection));
    CHECK_FALSE(stage.scene.addonPageOpen());
    CHECK(stage.scene.optionsOpen());
}

TEST_CASE("the title's options go on in silence when the page of add-ons cannot open",
          "[game][title][addon-page][assets]") {
    CountingDevice device;
    device.picturesLeft = 100000;
    TitleStage stage;
    stage.open(device);
    stage.moveToTheAddons();
    device.picturesLeft = 0;
    usize sounds = 0;
    const auto warnings = test::warningsWhile([&] { sounds = stage.soundsOf(kSelect); });
    CHECK(warnings.size() == 1);
    CHECK(sounds == 0);
    CHECK_FALSE(stage.scene.addonPageOpen());
    CHECK(stage.scene.optionsOpen());
    CHECK(stage.selectedCode() == SettingsMenu::kAddonsCode);
    device.picturesLeft = 100000;
    CHECK(stage.soundsOf(kSelect) == 1);
    CHECK(stage.scene.addonPageOpen());
}

TEST_CASE("a title that closes takes the page of add-ons with it",
          "[game][title][addon-page][assets]") {
    test::FakeRenderDevice device;
    TitleStage stage;
    stage.open(device);
    stage.moveToTheAddons();
    stage.scene.step(1, kSelect);
    REQUIRE(stage.scene.addonPageOpen());
    const u32 waits = device.idleWaits;
    stage.scene.close();
    CHECK_FALSE(stage.scene.addonPageOpen());
    CHECK(device.idleWaits == waits + 1);
}
