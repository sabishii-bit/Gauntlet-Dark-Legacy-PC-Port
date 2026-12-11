#include <algorithm>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/SoundSet.h"
#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderTypes.h"
#include "engine/ui/Canvas.h"

#include "DrawStreamDigest.h"
#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "FakeSoundtracks.h"
#include "FakeTitleBackdrops.h"
#include "LogCapture.h"
#include "TestSupport.h"
#include "game/audio/MenuSoundtracks.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/hud/ScriptedControlLabels.h"
#include "game/menu/MainMenuFactory.h"
#include "game/menu/TitleBackdrop.h"
#include "game/scenes/TitleScene.h"
#include "game/widgets/MenuInput.h"

namespace {

using namespace gdl;
using namespace gdl::game;

std::filesystem::path unpackedRoot() {
    return test::assetOrSkip("TITLE/textures.ngc").parent_path().parent_path();
}

struct Fixture {
    GameConfig config;
    StringTable strings;

    Fixture() { strings.load(test::dataDirectory() / "text", config.text.language); }

    GameServices context(SoundPlayer* sounds, std::filesystem::path root = unpackedRoot()) const {
        GameServices out;
        out.config = &config;
        out.strings = &strings;
        out.sounds = sounds;
        out.unpackedRoot = std::move(root);
        return out;
    }
};

TEST_CASE("title mouse click opens options and right click leaves them",
          "[game][title][mouse][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr); // Resolve SKIP before entering an assertion.
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    scene.render(device, projection, 640, 448);
    MenuInput click;
    click.pointer = Vec2{0.5f, 0.5f};
    click.pointerNormalized = true;
    click.pointerPressed = true;
    scene.step(1, click);
    REQUIRE(scene.menuOpen());
    CHECK_FALSE(scene.optionsOpen());
    // Start, Options and Quit to Desktop: the factory stands the rows from y=280.
    const auto transform = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    const auto clip = transform * Vec4{256, 328, 0.5f, 1};
    click.pointer = (Vec2{clip} + Vec2{1}) / 2.0f;
    scene.step(1, click);
    REQUIRE(scene.optionsOpen());
    CHECK(scene.settings().page() == SettingsMenu::Page::Root);
    MenuInput back;
    back.pointerBack = true;
    scene.step(1, back);
    CHECK(scene.settings().menu().closing());
}

TEST_CASE("the title screen refuses to open without unpacked data", "[game][title]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr, test::scratchDirectory("title-empty"));
    TitleScene scene;
    REQUIRE_FALSE(scene.open(device, context));
    REQUIRE_FALSE(scene.isOpen());
    REQUIRE(scene.step(1, MenuInput{.start = true}) == TitleOutcome::Running);
}

TEST_CASE("the title menu renders and plays music directly from the retail tree",
          "[game][title][assets][native-assets]") {
    const auto root = test::assetOrSkip("TITLE/objects.ngc").parent_path().parent_path();
    REQUIRE_FALSE(std::filesystem::exists(root / "TITLE/textures.json"));
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const Fixture fixture;
    const auto context = fixture.context(&player, root);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    REQUIRE(scene.arrowBound());
    REQUIRE(scene.musicPlaying());
    REQUIRE(player.voiceCount() == 1);
    scene.step(60, MenuInput{});
    scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
    REQUIRE(device.draws.size() >= 6);
    REQUIRE(scene.step(1, MenuInput{.start = true}) == TitleOutcome::Running);
    REQUIRE(scene.menuOpen());
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.startMenuOpen());
    REQUIRE_FALSE(scene.loading());
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.loading());
    REQUIRE(scene.step(TitleScene::kLoadingTicks, MenuInput{}) == TitleOutcome::StartGame);
    scene.close();
    REQUIRE_FALSE(scene.isOpen());
}

TEST_CASE("the glow fades in and the screen times out when idle", "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    REQUIRE(scene.isOpen());
    REQUIRE(scene.arrowBound());
    REQUIRE(scene.step(1, MenuInput{}) == TitleOutcome::Running);
    REQUIRE(scene.glowOpacity() == 4);
    REQUIRE(scene.step(59, MenuInput{}) == TitleOutcome::Running);
    REQUIRE(scene.glowOpacity() == 255);
    REQUIRE(scene.idleTicks() == TitleScene::kIdleTicks - 60);

    TitleOutcome outcome = TitleOutcome::Running;
    for (s32 i = 0; i < TitleScene::kIdleTicks && outcome == TitleOutcome::Running; ++i) {
        outcome = scene.step(1, MenuInput{});
    }
    REQUIRE(outcome == TitleOutcome::TimedOut);
    REQUIRE(scene.glowOpacity() == 0);
}

TEST_CASE("Start opens Local and Netplay and Local leads into story mode",
          "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    scene.step(100, MenuInput{});
    REQUIRE_FALSE(scene.menuOpen());
    REQUIRE(scene.step(1, MenuInput{.start = true}) == TitleOutcome::Running);
    REQUIRE(scene.menuOpen());
    REQUIRE(scene.idleTicks() == TitleScene::kIdleTicks);

    REQUIRE(scene.step(1, MenuInput{.back = true}) == TitleOutcome::Running);
    REQUIRE_FALSE(scene.menuOpen());

    scene.step(1, MenuInput{.start = true});
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.startMenuOpen());
    REQUIRE_FALSE(scene.loading());
    scene.step(1, MenuInput{.back = true});
    REQUIRE(scene.menuOpen());
    REQUIRE_FALSE(scene.startMenuOpen());
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.startMenuOpen());
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.loading());
    REQUIRE_FALSE(scene.menuOpen());
    TitleOutcome outcome = TitleOutcome::Running;
    s32 ticks = 0;
    while (outcome == TitleOutcome::Running && ticks < 100) {
        outcome = scene.step(1, MenuInput{});
        ++ticks;
    }
    REQUIRE(outcome == TitleOutcome::StartGame);
    REQUIRE(ticks == TitleScene::kLoadingTicks);
}

TEST_CASE("Escape backs out of the title's menus and never quits", "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr); // Resolve SKIP before entering an assertion.
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    const MenuInput escape{.escape = true};
    // On the bare title Escape opens nothing and ends nothing.
    REQUIRE(scene.step(1, escape) == TitleOutcome::Running);
    REQUIRE_FALSE(scene.menuOpen());
    scene.step(1, MenuInput{.start = true});
    REQUIRE(scene.menuOpen());
    // From the start page it returns to the menu, as Back does.
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.startMenuOpen());
    REQUIRE(scene.step(1, escape) == TitleOutcome::Running);
    REQUIRE(scene.menuOpen());
    REQUIRE_FALSE(scene.startMenuOpen());
    // Out of the question it leaves the game running, whichever answer the arrow is on.
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.quitConfirmOpen());
    scene.step(1, MenuInput{.down = true}); // Yes
    REQUIRE(scene.step(1, escape) == TitleOutcome::Running);
    REQUIRE(scene.menuOpen());
    REQUIRE_FALSE(scene.quitConfirmOpen());
    // From the menu it closes the menu, and the title stays.
    REQUIRE(scene.step(1, escape) == TitleOutcome::Running);
    REQUIRE_FALSE(scene.menuOpen());
    REQUIRE(scene.isOpen());
    scene.close();
}

TEST_CASE("Quit to Desktop asks first and quits on Yes", "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr); // Resolve SKIP before entering an assertion.
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    scene.step(1, MenuInput{.start = true});
    REQUIRE(scene.menuOpen());
    // Three rows: the factory lifts the column so Quit to Desktop ends above the bottom.
    REQUIRE(scene.titleMenu().definition().items.size() == 3);
    CHECK(scene.titleMenu().itemY(2) + scene.titleMenu().lineHeight() <=
          scene.screen().height - MainMenuFactory::kBottomMargin);
    CHECK(scene.titleMenu().itemY(0) >= MainMenuFactory::kHighestTop);
    CHECK(scene.titleMenu().definition().items[2].text == "Quit");
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.down = true}); // Start, Options, Quit
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.quitConfirmOpen());
    REQUIRE_FALSE(scene.startMenuOpen());
    // The question fits its parchment, as does anything a menu is given to write.
    CHECK(scene.titleMenu().definition().title == "Are you sure?");
    CHECK(scene.titleMenu().definition().fitWidth == 320);
    // No, the default, brings the menu back with Quit to Desktop still under the arrow.
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.menuOpen());
    REQUIRE_FALSE(scene.quitConfirmOpen());
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.quitConfirmOpen());
    // Backing out does the same.
    REQUIRE(scene.step(1, MenuInput{.back = true}) == TitleOutcome::Running);
    REQUIRE(scene.menuOpen());
    REQUIRE_FALSE(scene.quitConfirmOpen());
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.quitConfirmOpen());
    scene.step(1, MenuInput{.down = true});
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Quit);
    scene.close();
    REQUIRE_FALSE(scene.quitConfirmOpen());
}

TEST_CASE("the options menu opens over the title menu and fades away", "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.optionsOpen());
    REQUIRE(scene.menuOpen());
    CHECK(scene.settings().menu().definition().parchmentFont);
    CHECK_FALSE(scene.settings().menu().definition().prompts);
    CHECK(scene.settings().menu().definition().backLabel.empty());
    CHECK(scene.settings().menu().definition().selectLabel.empty());
    scene.step(1, MenuInput{.back = true});
    REQUIRE(scene.optionsOpen());
    scene.step(OptionMenu::kFadeTicks, MenuInput{});
    REQUIRE_FALSE(scene.optionsOpen());
    REQUIRE(scene.menuOpen());
}

TEST_CASE("rendering draws the backdrop, glow and text", "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    auto context = f.context(nullptr);
    TitleScene scene;
    bool prompted = false;
    test::ScriptedControlLabels labels;
    labels.answer = [&](s32 player, std::string_view action) {
        CHECK(player == -1);
        CHECK(action == "menuStart");
        prompted = true;
        return std::string("F2");
    };
    context.controlLabels = &labels;
    REQUIRE(scene.open(device, context));
    scene.step(30, MenuInput{});
    const Mat4 projection = makeScreenProjection(640.0f, 448.0f);
    scene.render(device, projection, 640.0f, 448.0f);
    CHECK_FALSE(prompted);
    // The user-requested title prompt is literal, independent of controller remapping.
    CHECK(f.strings.get("title.pressStart") == "Press Start");
    REQUIRE(device.draws.back().vertices.size() == 60U);     // ten non-space glyph quads
    CHECK(test::minCorner(device.draws.back()).y == 320.5f); // glyph raster's half-pixel inset
    REQUIRE(device.draws.size() >= 6);
    REQUIRE(device.draws[0].vertices.size() == 6);
    REQUIRE(device.draws[0].transform == Mat4{1});
    REQUIRE(test::minCorner(device.draws[0]) == Vec2{-1, -1});
    REQUIRE(test::maxCorner(device.draws[0]) == Vec2{1, 1});
    REQUIRE(test::maxCorner(device.draws[1]).x == 256.0f);

    device.draws.clear();
    scene.step(1, MenuInput{.start = true});
    scene.render(device, projection, 640.0f, 448.0f);
    REQUIRE(device.draws.size() >= 6);
    scene.close();
    REQUIRE_FALSE(scene.isOpen());
}

TEST_CASE("the title screen plays its music and menu sounds", "[game][title][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::assetOrSkip("audio/COMMON.vbk");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    const Fixture f;
    const auto context = f.context(&player);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    REQUIRE(scene.musicPlaying());
    REQUIRE(player.voiceCount() == 1);
    // AudioSelect(1), GUNE5D 800a0f64: always SELECT's 0xc0000, not a boss flag.
    SoundSet bank;
    REQUIRE(bank.load(context.unpackedRoot / "audio/SELECT"));
    const auto cue = bank.find("S_SELECTMUS");
    REQUIRE(cue.has_value());
    REQUIRE(bank.entry(*cue).id == 0xc0000);
    REQUIRE(bank.sequence(*cue).loops());
    AudioMixer expectedMixer(48000);
    SoundPlayer expectedPlayer(expectedMixer);
    expectedPlayer.play(bank.sequence(*cue), 1, SoundCategory::Music);
    std::vector<f32> actual(9600);
    std::vector<f32> expected(9600);
    mixer.mix(actual);
    expectedMixer.mix(expected);
    CHECK(actual == expected);
    scene.step(1, MenuInput{.start = true});
    REQUIRE(player.voiceCount() == 2);
    scene.step(1, MenuInput{.down = true});
    REQUIRE(player.voiceCount() == 3);
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.optionsOpen());
    REQUIRE(player.voiceCount() == 4);
    scene.step(1, MenuInput{.back = true});
    REQUIRE(scene.burning());
    REQUIRE(player.voiceCount() == 5);
    scene.close();
    player.update();
    REQUIRE_FALSE(scene.musicPlaying());
}

TEST_CASE("backing out of the options burns the scroll and blanks the controls",
          "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture f;
    const auto context = f.context(nullptr);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.optionsOpen());
    REQUIRE_FALSE(scene.burning());
    device.draws.clear();
    device.textureUpdates = 0;

    scene.step(1, MenuInput{.back = true});
    REQUIRE(scene.burning());
    REQUIRE(scene.optionsOpen());
    const Mat4 projection = makeScreenProjection(640.0f, 448.0f);
    scene.render(device, projection, 640.0f, 448.0f);
    REQUIRE(device.textureUpdates == 1);
    REQUIRE_FALSE(device.draws.empty());

    // Input is ignored until the burn ends: Back would otherwise close the title menu.
    scene.step(OptionMenu::kFadeTicks, MenuInput{.back = true});
    REQUIRE_FALSE(scene.optionsOpen());
    REQUIRE(scene.burning());
    REQUIRE(scene.menuOpen());
    scene.step(BurnDialogueScroll::kFrameCount * BurnDialogueScroll::kTicksPerFrame,
               MenuInput{.back = true});
    REQUIRE_FALSE(scene.burning());
    REQUIRE(scene.menuOpen());
    scene.step(1, MenuInput{.back = true});
    REQUIRE_FALSE(scene.menuOpen());
}

TEST_CASE("the clock and screen come from the configuration", "[game][title][assets]") {
    test::FakeRenderDevice device;
    Fixture f;
    f.config.timing.tickRate = 120;
    f.config.display.virtualWidth = 1024;
    const auto context = f.context(nullptr);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    REQUIRE(scene.tickRate() == 120);
    REQUIRE(scene.screen().width == 1024);
    REQUIRE(scene.update(0.5, MenuInput{}) == TitleOutcome::Running);
    REQUIRE(scene.time() == 6); // capped at six ticks per frame
    REQUIRE(scene.update(1.0 / 120.0 + 1e-6, MenuInput{}) == TitleOutcome::Running);
    REQUIRE(scene.time() == 7);
}

TEST_CASE("title options persist edits without beginning a game",
          "[game][title][settings][assets]") {
    test::FakeRenderDevice device;
    Fixture f;
    const auto context = f.context(nullptr);
    const auto file = test::scratchDirectory("title-settings") / "settings.json";
    test::FakeSettings settings;
    settings.target = &f.config;
    settings.hook = [&](const GameConfig& next) { next.saveFile(file); };
    TitleScene scene;
    REQUIRE(scene.open(device, context, &settings));
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.select = true}); // root options
    scene.step(1, MenuInput{.select = true}); // audio
    REQUIRE(scene.settings().page() == SettingsMenu::Page::Volume);
    MenuInput left;
    left.left = true;
    CHECK(scene.step(1, left) == TitleOutcome::Running);
    scene.step(1, {}); // release persists the slider's preview
    GameConfig saved;
    REQUIRE(saved.loadFile(file));
    CHECK(AudioSlider::value(saved.audio.musicVolume) == 127);
    CHECK_FALSE(scene.loading());
    scene.step(1, MenuInput{.back = true});
    CHECK(scene.settings().page() == SettingsMenu::Page::Root);
    CHECK_FALSE(scene.burning());
}

TEST_CASE("the title offers netplay without beginning offline character selection",
          "[game][title][assets]") {
    test::FakeRenderDevice device;
    const Fixture fixture;
    const auto context = fixture.context(nullptr);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.startMenuOpen());
    scene.step(1, MenuInput{.down = true});
    CHECK(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Netplay);
    CHECK_FALSE(scene.loading());
}

TEST_CASE("mouse follows Start to Local or Netplay and back preserves title navigation",
          "[game][title][mouse][assets]") {
    test::FakeRenderDevice device;
    const Fixture fixture;
    const auto context = fixture.context(nullptr);
    TitleScene scene;
    REQUIRE(scene.open(device, context));
    scene.render(device, makeScreenProjection(512, 384), 512, 384);
    MenuInput click;
    click.pointer = Vec2{256, 296}; // the first row, the factory's column starting at 280
    click.pointerPressed = true;
    scene.step(1, click); // Press Start
    REQUIRE(scene.menuOpen());
    CHECK_FALSE(scene.startMenuOpen());
    scene.step(1, click); // Start
    REQUIRE(scene.startMenuOpen());
    CHECK_FALSE(scene.loading());
    MenuInput back;
    back.pointerBack = true;
    scene.step(1, back);
    REQUIRE(scene.menuOpen());
    CHECK_FALSE(scene.startMenuOpen());
    scene.step(1, click);
    REQUIRE(scene.startMenuOpen());
    click.pointer = Vec2{256, 344};
    CHECK(scene.step(1, click) == TitleOutcome::Netplay);
    CHECK_FALSE(scene.loading());
    // Leaving the netplay overlay returns to this page, not offline character selection.
    scene.step(1, back);
    CHECK_FALSE(scene.startMenuOpen());
    scene.step(1, back);
    CHECK_FALSE(scene.menuOpen());
}

/** A title opened on a catalog offering the backdrop `fake`, `chosen` in its settings; the
 * device's idle waits are noted by each backdrop as it goes. */
struct BackdropFixture {
    test::FakeRenderDevice device;
    Fixture base;
    test::FakeTitleBackdrops backdrops;
    GameServices context;

    explicit BackdropFixture(std::string_view chosen) {
        base.config.display.titleBackdrop = chosen;
        context = base.context(nullptr); // Resolve SKIP before entering an assertion.
        context.titleBackdrops = &backdrops;
        backdrops.offered = {{.id = "fake", .label = "hud.style.fake", .usable = true}};
        backdrops.idleWaits = &device.idleWaits;
    }
};

/** One frame of `scene`: each draw the device was given. */
std::vector<test::RecordedDraw> frameOf(TitleScene& scene, test::FakeRenderDevice& device) {
    device.draws.clear();
    scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
    return device.draws;
}

/** Whether every vertex of `draw` has the colour `color`. */
bool coloured(const test::RecordedDraw& draw, Color color) {
    return !draw.vertices.empty() &&
           std::ranges::all_of(
               draw.vertices, [&](const ImmediateVertex& vertex) { return vertex.color == color; });
}

/** Whether `draw` is the black the title lays over the whole frame. */
bool blackFill(const test::RecordedDraw& draw) {
    return draw.transform == Mat4{1} && coloured(draw, Color::black()) &&
           test::minCorner(draw) == Vec2{-1, -1} && test::maxCorner(draw) == Vec2{1, 1};
}

std::string digestOf(std::span<const test::RecordedDraw> draws) {
    return test::hexBytes(test::drawStreamDigest(draws));
}

TEST_CASE("a chosen title backdrop is drawn in place of Dark Legacy's, under the prompt and menus",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture chosen("fake");
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    REQUIRE(chosen.backdrops.opened == std::vector<std::string>{"fake"});
    BackdropFixture own(kDarkLegacyTitleBackdrop);
    TitleScene darkLegacy;
    REQUIRE(darkLegacy.open(own.device, own.context));
    CHECK(own.backdrops.asks == 0); // Dark Legacy's own asks the catalog nothing

    for (const MenuInput& input : {MenuInput{}, MenuInput{.start = true}}) {
        scene.step(30, input);
        darkLegacy.step(30, input);
        const auto drawn = frameOf(scene, chosen.device);
        const auto expected = frameOf(darkLegacy, own.device);
        // Dark Legacy's frame: the black, the four tiles and the glow, then the rest.
        REQUIRE(expected.size() > 6);
        REQUIRE(blackFill(expected.front()));
        // The backdrop's scene comes before the canvas; standing nothing in depth that covers
        // the frame, it leaves the title's black first on the canvas, and then draws on it.
        REQUIRE(drawn.size() > 3);
        CHECK(coloured(drawn[0], test::FakeTitleBackdrop::kSceneColor));
        CHECK(blackFill(drawn[1]));
        CHECK(coloured(drawn[2], test::FakeTitleBackdrop::kCanvasColor));
        CHECK(digestOf(std::span(drawn).subspan(3)) == digestOf(std::span(expected).subspan(6)));
    }
    // It reads the title's clock and its glow's fade.
    const test::FakeBackdropCall& last = chosen.backdrops.record.calls.back();
    CHECK(last.part == test::FakeBackdropPart::Draw);
    CHECK(last.view.time == 60);
    CHECK(last.view.tickRate == 60);
    CHECK(last.view.logoOpacity == 255);
    CHECK_FALSE(last.view.logoHidden);
    CHECK_FALSE(last.view.optionsOpen);
    CHECK(chosen.backdrops.record.count("fake", test::FakeBackdropPart::Prepare) == 2);
    CHECK(chosen.backdrops.record.count("fake", test::FakeBackdropPart::Scene) == 2);
}

TEST_CASE("a title backdrop reads the title's own tick rate",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture chosen("fake");
    chosen.base.config.timing.tickRate = 120;
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    scene.step(7, MenuInput{});
    frameOf(scene, chosen.device);
    const test::FakeBackdropCall& last = chosen.backdrops.record.calls.back();
    CHECK(last.view.time == 7);
    CHECK(last.view.tickRate == 120);
}

TEST_CASE("a title backdrop's logo stays through the loading fade, only the glow fading out",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture chosen("fake");
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    scene.step(60, MenuInput{});
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Running);
    REQUIRE(scene.loading());
    // Each tick of "Loading..." up to the last before the game starts: the glow fades with the
    // timer and is gone under 8, but the logo is set aside only for the options and their burn.
    for (s32 left = TitleScene::kLoadingTicks - 1; left > 0; --left) {
        CAPTURE(left);
        REQUIRE(scene.step(1, MenuInput{}) == TitleOutcome::Running);
        frameOf(scene, chosen.device);
        const test::FakeBackdropCall& last = chosen.backdrops.record.calls.back();
        REQUIRE(last.part == test::FakeBackdropPart::Draw);
        CHECK_FALSE(last.view.logoHidden);
        CHECK_FALSE(last.view.optionsOpen);
        CHECK(last.view.logoOpacity == (left * 2 < 8 ? 0 : left * 2));
    }
    CHECK(scene.step(1, MenuInput{}) == TitleOutcome::StartGame);
}

TEST_CASE("a title backdrop is told the options page is open until its scroll starts to burn, and "
          "Dark Legacy's glow set aside through the burn",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture chosen("fake");
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    // The view the backdrop draws the frame after a step of `ticks` with `input` from.
    const auto viewAfter = [&](s32 ticks, const MenuInput& input) {
        scene.step(ticks, input);
        frameOf(scene, chosen.device);
        const test::FakeBackdropCall& last = chosen.backdrops.record.calls.back();
        REQUIRE(last.part == test::FakeBackdropPart::Draw);
        return last.view;
    };
    // Opening, the glow fading in, and the title menu: nothing is set aside.
    for (s32 tick = 1; tick < TitleScene::kGlowFadeInTicks; ++tick) {
        CAPTURE(tick);
        const TitleBackdropView view = viewAfter(1, MenuInput{});
        CHECK(view.logoOpacity < 255);
        CHECK_FALSE(view.logoHidden);
        CHECK_FALSE(view.optionsOpen);
    }
    for (const MenuInput& input : {MenuInput{.start = true}, MenuInput{.down = true}}) {
        const TitleBackdropView view = viewAfter(1, input);
        REQUIRE(scene.menuOpen());
        CHECK_FALSE(view.logoHidden);
        CHECK_FALSE(view.optionsOpen);
    }

    // The page is open from the frame Options is chosen, and through its fade-in both are aside.
    CHECK(viewAfter(1, MenuInput{.select = true}).optionsOpen);
    REQUIRE(scene.optionsOpen());
    for (s32 tick = 0; tick < OptionMenu::kFadeTicks; ++tick) {
        CAPTURE(tick);
        const TitleBackdropView view = viewAfter(1, MenuInput{});
        CHECK(view.logoHidden);
        CHECK(view.optionsOpen);
    }

    // Backing out burns the scroll: its text still fades, but the page is going, so only the glow
    // stays aside, until the burn ends.
    const TitleBackdropView backedOut = viewAfter(1, MenuInput{.back = true});
    REQUIRE(scene.burning());
    REQUIRE(scene.optionsOpen());
    CHECK(backedOut.logoHidden);
    CHECK_FALSE(backedOut.optionsOpen);
    const s32 burnTicks = BurnDialogueScroll::kFrameCount * BurnDialogueScroll::kTicksPerFrame;
    s32 burnt = 0;
    for (; scene.burning() && burnt <= burnTicks; ++burnt) {
        CAPTURE(burnt);
        const TitleBackdropView view = viewAfter(1, MenuInput{});
        CHECK(view.logoHidden == scene.burning());
        CHECK_FALSE(view.optionsOpen);
    }
    REQUIRE_FALSE(scene.burning());
    CHECK(burnt > OptionMenu::kFadeTicks); // the burn outlasted the text's fade

    // The menu again, then Start, Local and the loading fade: nothing is set aside.
    REQUIRE(scene.menuOpen());
    for (const MenuInput& input : {MenuInput{.back = true}, MenuInput{.start = true},
                                   MenuInput{.select = true}, MenuInput{.select = true}}) {
        const TitleBackdropView view = viewAfter(1, input);
        CHECK_FALSE(view.logoHidden);
        CHECK_FALSE(view.optionsOpen);
    }
    REQUIRE(scene.loading());
    while (scene.loading()) {
        const TitleBackdropView view = viewAfter(1, MenuInput{});
        CHECK_FALSE(view.logoHidden);
        CHECK_FALSE(view.optionsOpen);
    }
}

TEST_CASE("the title follows a backdrop chosen in its options at its next step, once the device "
          "has idled",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture title(kDarkLegacyTitleBackdrop);
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.optionsOpen());
    CHECK(title.backdrops.opened.empty());
    const u32 waits = title.device.idleWaits;

    // The options save the choice into the game's settings, which the title reads.
    title.base.config.display.titleBackdrop = "fake";
    scene.step(1, MenuInput{});
    CHECK(title.device.idleWaits == waits + 1);
    CHECK(title.backdrops.opened == std::vector<std::string>{"fake"});
    // It shows at once round the options' parchment, its logo hidden as Dark Legacy's glow is.
    const auto drawn = frameOf(scene, title.device);
    CHECK(std::ranges::any_of(drawn, [](const test::RecordedDraw& draw) {
        return coloured(draw, test::FakeTitleBackdrop::kCanvasColor);
    }));
    CHECK(title.backdrops.record.calls.back().view.logoHidden);
    CHECK(title.backdrops.record.calls.back().view.optionsOpen);
    REQUIRE(scene.optionsOpen());
    // A step with the choice standing waits for nothing.
    scene.step(1, MenuInput{});
    CHECK(title.device.idleWaits == waits + 1);

    // Back to Dark Legacy's: the backdrop goes once the device has idled.
    title.base.config.display.titleBackdrop = kDarkLegacyTitleBackdrop;
    scene.step(1, MenuInput{});
    CHECK(title.device.idleWaits == waits + 2);
    CHECK(title.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
    CHECK(title.backdrops.record.idleWaitsAtLetGo == std::vector<u32>{waits + 2});
    CHECK(std::ranges::none_of(frameOf(scene, title.device), [](const test::RecordedDraw& draw) {
        return coloured(draw, test::FakeTitleBackdrop::kCanvasColor);
    }));
}

TEST_CASE("without a catalog the title draws a chosen backdrop as Dark Legacy's",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture chosen("fake");
    chosen.context.titleBackdrops = nullptr;
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    BackdropFixture own(kDarkLegacyTitleBackdrop);
    TitleScene darkLegacy;
    REQUIRE(darkLegacy.open(own.device, own.context));
    scene.step(30, MenuInput{});
    darkLegacy.step(30, MenuInput{});
    CHECK(digestOf(frameOf(scene, chosen.device)) == digestOf(frameOf(darkLegacy, own.device)));
    CHECK(chosen.backdrops.asks == 0);
}

TEST_CASE("a title backdrop that throws leaves its frame to Dark Legacy's, and every frame after",
          "[game][title][title-backdrop][assets]") {
    const test::FakeBackdropPart part =
        GENERATE(test::FakeBackdropPart::Prepare, test::FakeBackdropPart::Scene,
                 test::FakeBackdropPart::Draw);
    CAPTURE(static_cast<s32>(part));
    BackdropFixture chosen("fake");
    chosen.backdrops.throwsIn = part;
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    BackdropFixture own(kDarkLegacyTitleBackdrop);
    TitleScene darkLegacy;
    REQUIRE(darkLegacy.open(own.device, own.context));
    scene.step(30, MenuInput{});
    darkLegacy.step(30, MenuInput{});

    std::vector<test::RecordedDraw> drawn;
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { drawn = frameOf(scene, chosen.device); });
    CHECK(warnings.size() == 1);
    const auto expected = frameOf(darkLegacy, own.device);
    if (part == test::FakeBackdropPart::Draw) {
        // Its scene stood before the canvas; the black covers what it drew, and Dark Legacy's
        // whole frame follows.
        REQUIRE(drawn.size() >= expected.size());
        CHECK(coloured(drawn.front(), test::FakeTitleBackdrop::kSceneColor));
        const usize tail = expected.size() - 1;
        CHECK(blackFill(drawn[drawn.size() - tail - 1]));
        CHECK(digestOf(std::span(drawn).last(tail)) == digestOf(std::span(expected).subspan(1)));
    } else {
        // It drew nothing: the frame is Dark Legacy's.
        CHECK(digestOf(drawn) == digestOf(expected));
    }

    // The next step lets it go once the device has idled, and opens it no more.
    const u32 waits = chosen.device.idleWaits;
    scene.step(1, MenuInput{});
    darkLegacy.step(1, MenuInput{});
    CHECK(chosen.device.idleWaits == waits + 1);
    CHECK(chosen.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
    CHECK(chosen.backdrops.record.idleWaitsAtLetGo == std::vector<u32>{waits + 1});
    CHECK(chosen.backdrops.opened == std::vector<std::string>{"fake"});
    CHECK(digestOf(frameOf(scene, chosen.device)) == digestOf(frameOf(darkLegacy, own.device)));
    scene.step(1, MenuInput{});
    CHECK(chosen.device.idleWaits == waits + 1);
}

TEST_CASE("a title backdrop whose scene covers the frame stands before the canvas with no black "
          "under it",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture chosen("fake");
    chosen.backdrops.covers = true;
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    scene.step(30, MenuInput{});
    const auto drawn = frameOf(scene, chosen.device);
    REQUIRE(drawn.size() > 2);
    // Its scene is drawn through the canvas's own transform onto the frame, before the canvas.
    CHECK(coloured(drawn[0], test::FakeTitleBackdrop::kSceneColor));
    CHECK(drawn[0].transform == makeVirtualScreenTransform(makeScreenProjection(640.0f, 448.0f),
                                                           512.0f, 384.0f, 640.0f, 448.0f));
    CHECK(coloured(drawn[1], test::FakeTitleBackdrop::kCanvasColor));
    CHECK(std::ranges::none_of(drawn, blackFill));
    std::vector<test::FakeBackdropPart> parts;
    parts.reserve(chosen.backdrops.record.calls.size());
    for (const test::FakeBackdropCall& call : chosen.backdrops.record.calls) {
        parts.push_back(call.part);
    }
    CHECK(parts == std::vector{test::FakeBackdropPart::Prepare, test::FakeBackdropPart::Scene,
                               test::FakeBackdropPart::Draw});
}

TEST_CASE("closing the title waits for the device before a chosen backdrop goes",
          "[game][title][title-backdrop][assets]") {
    BackdropFixture chosen("fake");
    TitleScene scene;
    REQUIRE(scene.open(chosen.device, chosen.context));
    const u32 waits = chosen.device.idleWaits;
    scene.close();
    CHECK(chosen.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
    CHECK(chosen.backdrops.record.idleWaitsAtLetGo == std::vector<u32>{waits + 1});
    // Dark Legacy's own backdrop holds nothing an expansion lent: its title closes as it did.
    BackdropFixture own(kDarkLegacyTitleBackdrop);
    TitleScene darkLegacy;
    REQUIRE(darkLegacy.open(own.device, own.context));
    const u32 ownWaits = own.device.idleWaits;
    darkLegacy.close();
    CHECK(own.device.idleWaits == ownWaits);
}

constexpr f32 kTone = 0.25f;          ///< how loud the test's soundtracks' music is
constexpr usize kSettleFrames = 1000; ///< past a gain ramp, and a stopped voice's fade, at 48 kHz
constexpr usize kListenFrames = 4800; ///< what a test listens to at a time
constexpr usize kDrainChunks = 60;    ///< six seconds of kListenFrames: past a menu's own sounds
/** What is read of a soundtrack's music while it waits for the menu: the player's lookahead. */
constexpr auto kAheadFrames =
    static_cast<usize>(SoundPlayer::kLookaheadSeconds * test::ToneTrack::kRate);

/** A title with sound whose soundtracks are the test's own, reached as the game reaches its own
 * (MenuSoundtracks): `fake`'s main menu music can be heard, `absent` is not installed and
 * `trackless` has none. Skips without the game data. */
struct MusicFixture {
    Fixture base;
    test::FakeRenderDevice device;
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    test::FakeSoundtracks tracks;
    MenuSoundtracks menu{tracks};
    GameServices context;

    explicit MusicFixture(std::string_view chosen = kDarkLegacySoundtrack) {
        test::assetOrSkip("audio/SELECT.vbk");
        test::assetOrSkip("audio/COMMON.vbk");
        choose(chosen);
        context = base.context(&player);
        context.soundtracks = &menu;
        // The menu's own sounds play on, unheard, so that what is heard is the music alone.
        player.setCategoryVolume(SoundCategory::Effects, 0.0f);
        tracks.tone = kTone;
        tracks.titles = {
            test::FakeSoundtracks::usable("fake"),
            {.id = "absent", .label = "soundtrack.absent", .installed = false, .hasTrack = true},
            {.id = "trackless",
             .label = "soundtrack.trackless",
             .installed = true,
             .hasTrack = false}};
    }

    /** Chooses `soundtrack` for Dark Legacy, as the title's options save it into the game's
     * settings. */
    void choose(std::string_view soundtrack) {
        base.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack),
                                                       std::string(soundtrack));
    }
    /** The next `frames` the title's player mixes. */
    std::vector<f32> mixed(usize frames) {
        std::vector<f32> out(frames * 2, 0.0f);
        mixer.mix(out);
        player.update();
        return out;
    }
    /** The next `frames` mixed, each sample alike, or -1 where they differ. */
    f32 listen(usize frames = kListenFrames) {
        const auto out = mixed(frames);
        return std::ranges::all_of(out, [&](f32 sample) { return sample == out.front(); })
                   ? out.front()
                   : -1.0f;
    }
    /** Mixes on until the menu's own sounds have ended, so only music has voices. */
    void drain() {
        for (usize chunk = 0; chunk < kDrainChunks; ++chunk) {
            mixed(kListenFrames);
        }
    }
};

/** The first `frames` of S_SELECTMUS played alone, as the title played it before any other
 * soundtrack's music stood beside it. */
std::vector<f32> selectMusicAlone(const std::filesystem::path& root, usize frames) {
    SoundSet bank;
    REQUIRE(bank.load(root / "audio/SELECT"));
    const auto cue = bank.find("S_SELECTMUS");
    REQUIRE(cue.has_value());
    AudioMixer mixer(48000);
    SoundPlayer player(mixer);
    player.play(bank.sequence(*cue), 1, SoundCategory::Music);
    std::vector<f32> out(frames * 2, 0.0f);
    mixer.mix(out);
    return out;
}

TEST_CASE("the title sets every soundtrack's main menu music out by the time its menu opens, and "
          "hears the one chosen",
          "[game][title][title-music][assets]") {
    MusicFixture title;
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    // Only music that can be heard is opened, as the title opens; Dark Legacy's plays alone.
    CHECK(title.tracks.titleAsks == 1);
    CHECK(title.tracks.opened == std::vector<std::string>{"fake"});
    CHECK(title.player.voiceCount() == 1);
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack);
    CHECK(scene.musicPlaying());
    CHECK(title.mixed(kListenFrames) ==
          selectMusicAlone(title.context.unpackedRoot, kListenFrames));
    // The rest have their openings read as they wait, and no more.
    CHECK(title.tracks.counts.at("fake")->frames == kAheadFrames);
    // The menu sets the rest out beside it, unheard, nothing opened again and nothing read at the
    // press.
    const SoundHandle own = scene.musicHandle();
    scene.step(1, MenuInput{.start = true});
    REQUIRE(scene.menuOpen());
    CHECK(title.tracks.counts.at("fake")->frames == kAheadFrames);
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack);
    CHECK(scene.musicHandle() == own);
    CHECK(title.tracks.opened.size() == 1);
    title.drain();
    CHECK(title.player.voiceCount() == 2);
    CHECK(title.tracks.counts.at("fake")->frames > kAheadFrames);
}

TEST_CASE("a soundtrack's main menu music waits silent under Press Start and begins from its "
          "start as the menu opens",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    CHECK(title.tracks.opened == std::vector<std::string>{"fake"});
    CHECK(scene.soundtrackHeard().empty());
    CHECK(scene.musicHandle() == kNoSound);
    CHECK_FALSE(scene.musicPlaying());
    CHECK(title.listen() == 0.0f);
    REQUIRE(scene.step(60, MenuInput{}) == TitleOutcome::Running);
    CHECK_FALSE(scene.musicPlaying());
    CHECK(title.listen() == 0.0f);
    CHECK(title.tracks.counts.at("fake")->frames == kAheadFrames);

    scene.step(1, MenuInput{.start = true});
    REQUIRE(scene.menuOpen());
    CHECK(scene.soundtrackHeard() == "fake");
    CHECK(scene.musicPlaying());
    CHECK(title.tracks.counts.at("fake")->frames == kAheadFrames);
    CHECK(title.tracks.counts.at("fake")->rewinds == 0);
    CHECK(title.listen() == kTone);
    CHECK(title.tracks.counts.at("fake")->frames > kAheadFrames);
}

TEST_CASE("a soundtrack chosen in the title's options is heard at its next step, nothing started "
          "again",
          "[game][title][title-music][assets]") {
    MusicFixture title;
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    scene.step(1, MenuInput{.start = true});
    const SoundHandle own = scene.musicHandle();
    title.mixed(kListenFrames);
    title.choose("fake");
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack); // until the title's next step
    scene.step(1, MenuInput{});
    CHECK(scene.soundtrackHeard() == "fake");
    const SoundHandle fake = scene.musicHandle();
    CHECK(fake != own);
    title.mixed(kSettleFrames);
    CHECK(title.listen() == kTone);
    // Each goes on from where it had come to: nothing opened, started or rewound.
    title.drain();
    CHECK(title.player.voiceCount() == 2);
    CHECK(title.player.isPlaying(own));
    CHECK(title.tracks.opened.size() == 1);
    CHECK(title.tracks.counts.at("fake")->rewinds == 0);

    // Back to Dark Legacy's while the options are open: the voice it left is heard again.
    scene.step(1, MenuInput{.down = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.optionsOpen());
    title.choose(kDarkLegacySoundtrack);
    scene.step(1, MenuInput{});
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack);
    CHECK(scene.musicHandle() == own);
    CHECK(title.player.isPlaying(fake));
    CHECK(title.tracks.opened.size() == 1);
}

TEST_CASE("music that will not open leaves Dark Legacy's heard and is not asked for again when "
          "the title reopens",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    title.tracks.refused = "fake";
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    CHECK(title.tracks.opened == std::vector<std::string>{"fake"});
    CHECK(title.player.voiceCount() == 1);
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack);
    CHECK(scene.musicPlaying());
    CHECK(title.mixed(kListenFrames) ==
          selectMusicAlone(title.context.unpackedRoot, kListenFrames));
    scene.close();
    REQUIRE(scene.open(title.device, title.context));
    CHECK(title.tracks.titleAsks == 2);
    CHECK(title.tracks.opened == std::vector<std::string>{"fake"});
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack);
    // The choice is kept.
    CHECK(title.base.config.audio.soundtrackFor(kDarkLegacySoundtrack) == "fake");
}

TEST_CASE("music whose opening throws is told of once, leaves Dark Legacy's heard and is not asked "
          "for again when the title reopens",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    title.tracks.throwing = "fake";
    TitleScene scene;
    bool opened = false;
    const auto first = test::logWhile([&] { opened = scene.open(title.device, title.context); });
    REQUIRE(opened);
    CHECK(first.failure == nullptr);
    CHECK(std::ranges::count_if(first.warnings, [](const std::string& warning) {
              return warning.contains("fake main menu music");
          }) == 1);
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack);
    CHECK(title.player.voiceCount() == 1);
    scene.close();
    const auto again = test::logWhile([&] { opened = scene.open(title.device, title.context); });
    REQUIRE(opened);
    CHECK(again.failure == nullptr);
    CHECK(std::ranges::none_of(again.warnings, [](const std::string& warning) {
        return warning.contains("fake main menu music");
    }));
    CHECK(title.tracks.opened == std::vector<std::string>{"fake"});
    CHECK(scene.soundtrackHeard() == kDarkLegacySoundtrack);
}

TEST_CASE("each opening of the title sets every soundtrack's music out again, and closing it "
          "stops them all",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    scene.step(1, MenuInput{.start = true});
    const SoundHandle first = scene.musicHandle();
    REQUIRE(first != kNoSound);
    const auto firstTrack = title.tracks.counts.at("fake");
    scene.close();
    CHECK_FALSE(scene.musicPlaying());
    CHECK_FALSE(title.player.isPlaying(first));
    title.drain();
    CHECK(title.player.voiceCount() == 0);

    REQUIRE(scene.open(title.device, title.context));
    CHECK(title.tracks.opened == std::vector<std::string>{"fake", "fake"});
    CHECK(title.tracks.counts.at("fake") != firstTrack);
    CHECK(scene.musicHandle() == kNoSound);
    CHECK(title.player.voiceCount() == 1);
    scene.step(1, MenuInput{.start = true});
    CHECK(scene.musicHandle() != first);
    CHECK(scene.soundtrackHeard() == "fake");
    CHECK(title.tracks.counts.at("fake")->rewinds == 0);
}

TEST_CASE("going back to Press Start stops a soundtrack's main menu music, and the menu starts "
          "it again from its start",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    scene.step(1, MenuInput{.start = true});
    const SoundHandle first = scene.musicHandle();
    CHECK(title.listen() == kTone);
    scene.step(1, MenuInput{.back = true});
    REQUIRE_FALSE(scene.menuOpen());
    CHECK(scene.soundtrackHeard().empty());
    CHECK_FALSE(scene.musicPlaying());
    CHECK_FALSE(title.player.isPlaying(first));
    title.mixed(kSettleFrames);
    CHECK(title.listen() == 0.0f);
    CHECK(title.tracks.counts.at("fake")->rewinds == 1);
    const usize read = title.tracks.counts.at("fake")->frames;
    // The same music, never opened again, starts over as the menu opens again, its opening read
    // as it went back to wait.
    scene.step(1, MenuInput{.start = true});
    CHECK(scene.soundtrackHeard() == "fake");
    CHECK(scene.musicHandle() != first);
    CHECK(title.tracks.opened.size() == 1);
    CHECK(title.tracks.counts.at("fake")->rewinds == 1);
    CHECK(title.tracks.counts.at("fake")->frames == read);
    CHECK(title.listen() == kTone);

    // Dark Legacy's chosen plays on throughout, the other music joining and parting unheard.
    MusicFixture own;
    TitleScene darkLegacy;
    REQUIRE(darkLegacy.open(own.device, own.context));
    const SoundHandle heard = darkLegacy.musicHandle();
    REQUIRE(heard != kNoSound);
    // Unheard, the other music costs the press no reading either.
    darkLegacy.step(1, MenuInput{.start = true});
    CHECK(own.tracks.counts.at("fake")->frames == kAheadFrames);
    CHECK(darkLegacy.musicHandle() == heard);
    darkLegacy.step(1, MenuInput{.back = true});
    REQUIRE_FALSE(darkLegacy.menuOpen());
    CHECK(darkLegacy.musicHandle() == heard);
    CHECK(darkLegacy.musicPlaying());
    CHECK(own.tracks.counts.at("fake")->rewinds == 1);
    darkLegacy.step(1, MenuInput{.start = true});
    CHECK(darkLegacy.musicHandle() == heard);
    CHECK(darkLegacy.soundtrackHeard() == kDarkLegacySoundtrack);
}

TEST_CASE("Local's loading fade keeps the music heard up to character selection",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.startMenuOpen());
    scene.step(1, MenuInput{.select = true});
    REQUIRE(scene.loading());
    REQUIRE_FALSE(scene.menuOpen());
    REQUIRE(scene.step(TitleScene::kLoadingTicks - 1, MenuInput{}) == TitleOutcome::Running);
    CHECK(scene.soundtrackHeard() == "fake");
    CHECK(scene.musicPlaying());
    CHECK(title.listen() == kTone);
    CHECK(scene.step(1, MenuInput{}) == TitleOutcome::StartGame);
    CHECK(scene.musicPlaying());
}

TEST_CASE("the netplay pages leave the title's music playing",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    scene.step(1, MenuInput{.start = true});
    scene.step(1, MenuInput{.select = true});
    scene.step(1, MenuInput{.down = true});
    REQUIRE(scene.step(1, MenuInput{.select = true}) == TitleOutcome::Netplay);
    CHECK(scene.menuOpen());
    CHECK(scene.soundtrackHeard() == "fake");
    CHECK(scene.musicPlaying());
    CHECK(title.listen() == kTone);
}

TEST_CASE("a title left idle at Press Start times out having never played the music waiting",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    REQUIRE(scene.step(TitleScene::kIdleTicks, MenuInput{}) == TitleOutcome::TimedOut);
    CHECK(title.tracks.counts.at("fake")->frames == kAheadFrames);
    scene.close();
    title.drain();
    CHECK(title.player.voiceCount() == 0);
}

TEST_CASE("the title hands the music heard to character selection and stops the rest",
          "[game][title][title-music][assets]") {
    MusicFixture title("fake");
    TitleScene scene;
    REQUIRE(scene.open(title.device, title.context));
    scene.step(1, MenuInput{.start = true});
    const SoundHandle heard = scene.musicHandle();
    REQUIRE(heard != kNoSound);
    scene.releaseMusic();
    CHECK(scene.musicHandle() == kNoSound);
    CHECK_FALSE(scene.musicPlaying());
    scene.close();
    CHECK(title.player.isPlaying(heard));
    title.drain();
    CHECK(title.player.voiceCount() == 1);
    CHECK(title.listen() == kTone);
    title.player.stop(heard);
}

} // namespace
