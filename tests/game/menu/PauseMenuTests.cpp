#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/app/Application.h"
#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/menu/PauseMenu.h"
#include "game/widgets/BurnDialogueScroll.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** Exercises the overlay above an already drawn background on the real Vulkan device. */
class PauseDismissalApplication final : public Application {
public:
    PauseDismissalApplication(ApplicationDesc desc, const std::filesystem::path& root)
        : Application(std::move(desc)) {
        m_context.config = &m_config;
        m_context.unpackedRoot = root;
    }
    s32 completions() const { return m_completions; }

protected:
    void onInit() override { REQUIRE(m_menu.open(renderDevice(), m_context, m_party, 0)); }
    void onUpdate(f64 /*seconds*/) override {
        // One authored tick per presented frame gives every cutout an upload,
        // independently of shader compilation or asset-loading time in this probe.
        MenuInput leave;
        leave.start = m_framesInMenu == 2 && m_completions == 0;
        leave.back = m_framesInMenu == 2 && m_completions == 1;
        if (m_menu.update(1.0 / 60, leave) == PauseOutcome::Resume) {
            ++m_completions;
            m_menu.close();
            if (m_completions == 2) {
                requestQuit();
            } else {
                REQUIRE(m_menu.open(renderDevice(), m_context, m_party, 0));
                m_framesInMenu = 0;
            }
        }
    }
    void onRender(RenderDevice& device) override {
        const Mat4 projection = makeScreenProjection(640, 448);
        m_menu.prepare(device);
        m_background.begin(device, projection);
        m_background.fill(Rect{0, 0, 640, 448}, Color::rgba(40, 70, 40));
        m_background.end();
        m_menu.render(device, projection, 640, 448);
        ++m_framesInMenu;
    }
    void onShutdown() override { m_menu.close(); }

private:
    const GameConfig m_config;
    GameServices m_context;
    const std::array<PartyMember, 1> m_party{};
    PauseMenu m_menu;
    Canvas m_background;
    s32 m_framesInMenu = 0;
    s32 m_completions = 0;
};

TEST_CASE("Vulkan can render and reopen the pause dismissal over a populated frame",
          "[gpu][pause][pause-upload-order][assets]") {
    const auto root = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    ApplicationDesc desc;
    desc.window.title = "GDL pause dismissal regression";
    desc.window.width = 640;
    desc.window.height = 448;
    desc.assetDirectory = root;
    desc.maxFrameRate = 60;
    desc.maxFrames = 120;
    PauseDismissalApplication app(std::move(desc), root);
    REQUIRE(app.run() == 0);
    CHECK(app.completions() == 2);
}

TEST_CASE("pause dismissal never uploads texture pixels after the background is drawn",
          "[pause][pause-dismiss][pause-upload-order][assets]") {
    test::FakeRenderDevice device;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    TextureSet reference;
    REQUIRE(reference.load(context.unpackedRoot / "STATIC"));
    const auto scroll = reference.find("SCROLL_A");
    const auto mask = reference.find("GREENCIRCTRANSM");
    REQUIRE(scroll);
    REQUIRE(mask);
    REQUIRE(*mask + 1 < reference.size());
    const auto firstSheet =
        BurnDialogueScroll::composite(reference.image(*scroll), reference.image(*mask + 1));
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0));
    MenuInput back;
    back.back = true;
    REQUIRE(menu.update(0, back) == PauseOutcome::Running);
    REQUIRE(device.beginFrame());
    const auto created = device.texturesCreated;
    menu.prepare(device);
    // The first sheet is uploaded at texture creation; subsequent sheets update it.
    REQUIRE(device.texturesCreated == created + 1);
    REQUIRE(device.textureUpdates == 0);
    const auto uploads = device.textureUpdates;
    Canvas background;
    background.begin(device, Mat4{1});
    background.fillScreen(Color::black());
    background.end();
    REQUIRE_FALSE(device.draws.empty());
    menu.render(device, Mat4{1}, 640, 448);
    CHECK(device.textureUpdates == uploads);
    CHECK(device.texturesCreated == created + 1);
    CHECK(std::ranges::any_of(device.draws, [&](const auto& draw) {
        const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
        return texture != nullptr && texture->pixels == firstSheet.pixels;
    }));
    device.endFrame();
}

TEST_CASE("resuming waits for the native acid scroll and blocks all menu input during it",
          "[pause][pause-dismiss][assets]") {
    const bool useStart = GENERATE(false, true);
    test::FakeRenderDevice device;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    TextureSet reference;
    REQUIRE(reference.load(context.unpackedRoot / "STATIC"));
    const auto ring = reference.find("GREENCIRCTRANS");
    REQUIRE(ring);
    REQUIRE(*ring + 21 < reference.size());
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0));
    const Rect area = menu.menu().backdropArea();
    MenuInput leave;
    leave.start = useStart;
    leave.back = !useStart;
    // OptionsDone (80070BDC) holds play until ServeFireScroll's 21 frames, two ticks each.
    REQUIRE(menu.update(0, leave) == PauseOutcome::Running);
    CHECK(menu.isOpen());
    CHECK_FALSE(menu.musicAudible());
    CHECK(menu.menu().backdropReleased());
    CHECK(menu.menu().closing());
    MenuInput ignored;
    ignored.select = true;
    ignored.down = true;
    ignored.back = true;
    ignored.start = true;
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    const auto created = device.texturesCreated;
    for (u32 tick = 0; tick < 42; ++tick) {
        CAPTURE(tick);
        device.draws.clear();
        REQUIRE(device.beginFrame());
        menu.prepare(device);
        CHECK(device.texturesCreated == created + 1);
        const auto uploads = device.textureUpdates;
        menu.render(device, projection, 640, 448);
        CHECK(device.textureUpdates == uploads);
        CHECK(device.texturesCreated == created + 1);
        device.endFrame();
        const auto& expected = reference.image(*ring + 1 + tick / 2);
        const auto found = std::ranges::find_if(device.draws, [&](const auto& draw) {
            const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
            return texture != nullptr && texture->pixels == expected.pixels &&
                   test::minCorner(draw) == Vec2{area.x, area.y} &&
                   test::maxCorner(draw) == Vec2{area.right(), area.bottom()};
        });
        REQUIRE(found != device.draws.end());
        CHECK(menu.menu().selection() == 0);
        const auto outcome = menu.update(1.0 / 60, ignored);
        CHECK(outcome == (tick == 41 ? PauseOutcome::Resume : PauseOutcome::Running));
    }
    // Twenty-one frames: one initial texture creation, then twenty replacements.
    CHECK(device.textureUpdates == 20);
    menu.close();
    REQUIRE(menu.open(device, context, party, 0));
    CHECK_FALSE(menu.menu().backdropReleased());
    CHECK_FALSE(menu.menu().closing());
    CHECK(menu.update(0, {}) == PauseOutcome::Running);
    // Teardown is also legal before the wipe ends; reopened menus must not retain its borrows.
    REQUIRE(menu.update(0, leave) == PauseOutcome::Running);
    REQUIRE(device.beginFrame());
    menu.prepare(device);
    menu.render(device, projection, 640, 448);
    device.endFrame();
    const auto uploads = device.textureUpdates;
    menu.close();
    REQUIRE(menu.open(device, context, party, 0));
    MenuInput down;
    down.down = true;
    menu.update(0, down);
    CHECK(menu.menu().selection() == 1);
    menu.render(device, projection, 640, 448);
    CHECK(device.textureUpdates == uploads);
}

TEST_CASE("resuming plays only the scroll dismissal without a navigation ding",
          "[pause][pause-dismiss][assets]") {
    const s32 inputKind = GENERATE(0, 1, 2, 3);
    test::assetOrSkip("audio/COMMON.vbk");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0));
    CHECK(sounds.voiceCount() == 1);
    MenuInput back;
    back.back = inputKind == 0;
    back.start = inputKind == 1;
    back.escape = inputKind == 2;
    back.pointerBack = inputKind == 3;
    CHECK(menu.update(0, back) == PauseOutcome::Running);
    // The menu-opening cue and StartFireScroll's handle19, with no separate
    // exit/select cue for resuming. Ordinary submenu navigation keeps its cues.
    CHECK(sounds.voiceCount() == 2);
    SoundSet common;
    REQUIRE(common.load(context.unpackedRoot / "audio/COMMON"));
    const auto opening = common.find("S_OPTMENUSEL");
    const auto scroll = common.find("S_OPTMENUSCROLL");
    REQUIRE(opening);
    REQUIRE(scroll);
    AudioMixer referenceMixer(48000);
    SoundPlayer referenceSounds(referenceMixer);
    REQUIRE(referenceSounds.play(common.sequence(*opening)) != kNoSound);
    REQUIRE(referenceSounds.play(common.sequence(*scroll)) != kNoSound);
    std::array<f32, 4096> actual{};
    std::array<f32, 4096> expected{};
    mixer.mix(actual);
    referenceMixer.mix(expected);
    REQUIRE(std::ranges::any_of(expected, [](f32 sample) { return sample != 0; }));
    CHECK(actual == expected);
    CHECK(menu.update(0.5, back) == PauseOutcome::Running);
    CHECK(sounds.voiceCount() == 2);
    CHECK(menu.update(0.2, back) == PauseOutcome::Resume);
    CHECK(sounds.voiceCount() == 2);
}

TEST_CASE("the Controls page is heard like the other settings pages",
          "[pause][settings][controls][assets]") {
    test::assetOrSkip("audio/COMMON.vbk");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0));
    MenuInput select;
    select.select = true;
    MenuInput down;
    down.down = true;
    MenuInput back;
    back.back = true;
    const auto step = [&](const MenuInput& input) {
        const auto before = sounds.voiceCount();
        REQUIRE(menu.update(1.0 / 60, input) == PauseOutcome::Running);
        REQUIRE(menu.update(1.0 / 60, {}) == PauseOutcome::Running);
        return static_cast<s32>(sounds.voiceCount() - before);
    };
    CHECK(step(select) == 1); // Settings
    // Audio, Game Options, Compass, Graphics, Controls.
    CHECK(step(down) == 1);
    CHECK(step(down) == 1);
    CHECK(step(down) == 1);
    CHECK(step(down) == 1);
    CHECK(step(select) == 1); // Controls: the list of players
    CHECK(step(down) == 1);   // Player 2
    CHECK(step(select) == 1); // Player 2's bindings
    CHECK(step(down) == 1);
    CHECK(step(back) == 1); // back to the list of players
    CHECK(step(back) == 1); // back to the settings
    CHECK(step(back) == 1); // back to the pause menu
}

TEST_CASE("a step back from each of Game Options' own pages is heard",
          "[pause][settings][hud-settings][assets]") {
    test::assetOrSkip("audio/COMMON.vbk");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    test::FakeSettings settings;
    // A look besides Dark Legacy's that can be drawn, so that Game Options lists the HUD page.
    settings.hudOffers = {{.id = "fake", .label = "hud.style.fake", .usable = true}};
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0, &settings));
    MenuInput select;
    select.select = true;
    MenuInput down;
    down.down = true;
    MenuInput back;
    back.back = true;
    const auto step = [&](const MenuInput& input) {
        const auto before = sounds.voiceCount();
        REQUIRE(menu.update(1.0 / 60, input) == PauseOutcome::Running);
        REQUIRE(menu.update(1.0 / 60, {}) == PauseOutcome::Running);
        return static_cast<s32>(sounds.voiceCount() - before);
    };
    CHECK(step(select) == 1); // Settings
    CHECK(step(down) == 1);
    CHECK(step(select) == 1); // Game Options
    // Difficulty, Multiplayer, Combat and HUD, each opened from its row and left by Back,
    // which lands on that row again.
    for (s32 row = 0; row < 4; ++row) {
        CAPTURE(row);
        CHECK(step(select) == 1);
        CHECK(step(back) == 1); // back to Game Options
        CHECK(step(down) == 1);
    }
    CHECK(step(back) == 1); // back to the settings
    CHECK(step(back) == 1); // back to the pause menu
}

TEST_CASE("pause acid dismissal retains fractional ticks at different update rates",
          "[pause][pause-dismiss][assets]") {
    const s32 rate = GENERATE(30, 60, 144, 240);
    test::FakeRenderDevice device;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0));
    MenuInput back;
    back.back = true;
    REQUIRE(menu.update(0, back) == PauseOutcome::Running);
    const s32 updates = rate * 7 / 10;
    for (s32 step = 1; step < updates; ++step) {
        CHECK(menu.update(1.0 / rate, {}) == PauseOutcome::Running);
    }
    CHECK(menu.update(0.7 - static_cast<f64>(updates - 1) / rate, {}) == PauseOutcome::Resume);
}

TEST_CASE("pause reopening or destruction stops its borrowed bank voices but not other audio",
          "[pause][pause-dismiss][pause-audio-lifetime][assets]") {
    test::assetOrSkip("audio/COMMON.vbk");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const SoundClip unrelatedClip{48000, 1, std::vector<f32>(480, 0.01f)};
    SoundSequence unrelatedSequence;
    unrelatedSequence.steps.push_back({&unrelatedClip, true, true});
    const auto unrelated = sounds.play(unrelatedSequence);
    REQUIRE(sounds.isPlaying(unrelated));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    const std::array party{PartyMember{}};
    std::array<f32, 960> audio{};
    const auto audioStep = [&] {
        mixer.mix(audio); // Ten milliseconds drains the owned voices' stop ramps.
        sounds.update();
    };
    {
        PauseMenu menu;
        REQUIRE(menu.open(device, context, party, 0));
        MenuInput back;
        back.back = true;
        REQUIRE(menu.update(0, back) == PauseOutcome::Running);
        REQUIRE(sounds.voiceCount() == 3);             // External loop, open and acid-scroll cues.
        REQUIRE(menu.open(device, context, party, 0)); // Reloads COMMON while the cues are live.
        audioStep();
        CHECK(sounds.isPlaying(unrelated));
        CHECK(sounds.voiceCount() == 2); // Only the new opening cue and unrelated loop survive.
        REQUIRE(menu.update(0, back) == PauseOutcome::Running);
        SECTION("explicit close releases borrowed voices before another bank reload") {
            menu.close();
            audioStep();
            CHECK(sounds.voiceCount() == 1);
            REQUIRE(menu.open(device, context, party, 0));
        }
        SECTION("destruction may also interrupt an active dismissal") {}
    }
    audioStep();
    CHECK(sounds.voiceCount() == 1);
    CHECK(sounds.isPlaying(unrelated));
    // Keep feeding beyond the sound player's lookahead, after PauseMenu's bank is destroyed.
    for (s32 step = 0; step < 200; ++step) {
        audioStep();
    }
    CHECK(sounds.voiceCount() == 1);
    CHECK(sounds.isPlaying(unrelated));
    CHECK(std::ranges::all_of(audio, [](f32 value) { return value == 0.01f; }));
}

TEST_CASE("pause draws the five native rune seal frames on the menus that request them",
          "[pause][pause-seal][assets]") {
    test::FakeRenderDevice device;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    TextureSet reference;
    REQUIRE(reference.load(context.unpackedRoot / "STATIC"));
    const auto seal = reference.find("LOGO_BURN1");
    REQUIRE(seal);
    REQUIRE(*seal + 5 <= reference.size());
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0));
    // OPTMENU_TOWER/INGAME (8011E218/8011E4E4) share the native seal rectangle.
    // show_optmenu advances its five consecutive texture entries every eight menu ticks.
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    const auto canvasProjection = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    const auto isSeal = [](const test::RecordedDraw& draw) {
        return test::minCorner(draw) == Vec2{290, 142} && test::maxCorner(draw) == Vec2{514, 314};
    };
    for (u32 tick = 0; tick <= 40; ++tick) {
        CAPTURE(tick);
        device.draws.clear();
        menu.render(device, projection, 640, 448);
        const auto found = std::ranges::find_if(device.draws, isSeal);
        REQUIRE(found != device.draws.end());
        REQUIRE(found->texture);
        const auto& expected = reference.image(*seal + (tick / 8) % 5);
        const auto* actual = dynamic_cast<const test::FakeTexture*>(found->texture);
        REQUIRE(actual);
        CHECK(actual->pixels == expected.pixels);
        CHECK(found->transform == canvasProjection);
        if (tick != 40) {
            menu.update(1.0 / 60, {});
        }
    }
    MenuInput select;
    select.select = true;
    MenuInput back;
    back.back = true;
    MenuInput down;
    down.down = true;
    menu.update(1.0 / 60, select); // Settings records 8011E390/8011E638 also carry the seal.
    device.draws.clear();
    menu.render(device, projection, 640, 448);
    CHECK(std::ranges::any_of(device.draws, isSeal));
    menu.update(1.0 / 60, select); // Audio's record 8011E9C8 has no seal.
    device.draws.clear();
    menu.render(device, projection, 640, 448);
    CHECK(std::ranges::none_of(device.draws, isSeal));
    menu.update(1.0 / 60, back);
    menu.update(1.0 / 60, down); // Game Options is now available from pause as well.
    menu.update(1.0 / 60, down); // Compass, native record 8011EF60, retains the seal.
    menu.update(1.0 / 60, select);
    device.draws.clear();
    menu.render(device, projection, 640, 448);
    CHECK(std::ranges::any_of(device.draws, isSeal));
    menu.update(1.0 / 60, back);
    menu.update(1.0 / 60, back);
    CHECK_FALSE(menu.menu().backdropReleased());
    CHECK_FALSE(menu.menu().closing());
    for (s32 row = 0; row < 4; ++row) {
        menu.update(1.0 / 60, down);
    }
    menu.update(1.0 / 60, select); // The smaller Quit Game choice has no seal.
    device.draws.clear();
    menu.render(device, projection, 640, 448);
    CHECK(std::ranges::none_of(device.draws, isSeal));
}

TEST_CASE("pause loads the native axe and plays navigation and timed volume samples",
          "[pause][audio-samples][assets]") {
    test::assetOrSkip("audio/COMMON.vbk");
    test::assetOrSkip("POWERUPS/objects.ngc");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    test::FakeSettings settings;
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0, &settings));
    REQUIRE(menu.arrowBound());
    CHECK(sounds.voiceCount() == 1); // opening select
    MenuInput choose;
    choose.select = true;
    menu.update(1.0 / 60, choose); // Settings
    menu.update(1.0 / 60, choose); // Audio
    CHECK(sounds.voiceCount() == 3);
    MenuInput down;
    down.down = true;
    menu.update(1.0 / 60, down); // Effects
    CHECK(sounds.voiceCount() == 4);
    menu.update(1.0, {});
    CHECK(sounds.voiceCount() == 5); // heartbeat preview
    MenuInput right;
    right.rightHeld = true;
    menu.update(0.1, right);
    CHECK(sounds.voiceCount() == 5); // changing volume does not click every frame
    MenuInput back;
    back.back = true;
    menu.update(1.0 / 60, back);
    CHECK(sounds.voiceCount() == 6);
    menu.close();
    CHECK_FALSE(menu.arrowBound());
}

TEST_CASE("pause mouse targets work after letterboxing for controller-owned pauses",
          "[pause][mouse][assets]") {
    test::FakeRenderDevice device;
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    std::array party{PartyMember{}};
    party[0].player = 2;
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 2));
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    menu.render(device, projection, 640, 448);
    const auto area = menu.menu().itemArea(2); // Shop, a real tower action.
    const auto transform = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    const auto clip = transform * Vec4{area.x + 1, area.y + 1, 0.5f, 1};
    MenuInput click;
    click.pointer = (Vec2{clip} + Vec2{1}) / 2.0f;
    click.pointerNormalized = true;
    click.pointerPressed = true;
    CHECK(menu.update(1.0 / 60, click) == PauseOutcome::Shop);
    MenuInput back;
    back.pointerBack = true;
    CHECK(menu.update(1.0 / 60, back) == PauseOutcome::Running);
    CHECK(menu.update(0.7, {}) == PauseOutcome::Resume);
}

TEST_CASE("pause menu refuses absent artwork or a player outside the party", "[pause]") {
    test::FakeRenderDevice device;
    GameServices context;
    PauseMenu menu;
    context.unpackedRoot = test::scratchDirectory("pause-empty");
    const std::array party{PartyMember{}};
    CHECK_FALSE(menu.open(device, context, party, 3));
    CHECK_FALSE(menu.open(device, context, party, 0));
    CHECK_FALSE(menu.isOpen());
}

TEST_CASE("pause menu time retains fractions across thirty sixty and uncapped update rates",
          "[pause][graphics][assets]") {
    test::FakeRenderDevice device;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    const std::array party{PartyMember{}};
    PauseMenu menu;
    for (const s32 rate : {30, 60, 144, 240}) {
        CAPTURE(rate);
        REQUIRE(menu.open(device, context, party, 0));
        for (s32 frame = 0; frame < rate; ++frame) {
            menu.update(1.0 / rate, {});
        }
        CHECK(menu.menu().time() == 60);
        menu.update(0.0, {});
        CHECK(menu.menu().time() == 60);
    }
    menu.close();
}
TEST_CASE("pause menus route character management and preserve the live party", "[pause][assets]") {
    test::FakeRenderDevice device;
    GameConfig config;
    config.save.directory = test::scratchDirectory("pause-files").string();
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    test::FakeSettings settings;
    settings.target = &config;
    std::array party{PartyMember{}};
    party[0].player = 2;
    party[0].save.name = "PAUSE";
    party[0].save.gold = 123;
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 2, &settings));
    CHECK(menu.player() == 2);
    CHECK(menu.menu().definition().parchmentFont);
    CHECK_FALSE(menu.menu().definition().prompts);
    CHECK(menu.menu().definition().backLabel.empty());
    CHECK(menu.menu().definition().selectLabel.empty());
    MenuInput down;
    down.down = true;
    MenuInput select;
    select.select = true;
    select.start = true; // Enter is both menu-select and menu-start by default.
    MenuInput back;
    back.back = true;
    const auto step = [&](const MenuInput& input) { return menu.update(1.0 / 60, input); };
    menu.render(device, makeLetterboxProjection(640, 448, 2560, 1080), 640, 448);
    CHECK_FALSE(device.draws.empty());
    REQUIRE(device.draws.front().transform == Mat4{1});
    CHECK(test::minCorner(device.draws.front()) == Vec2{-1, -1});
    CHECK(test::maxCorner(device.draws.front()) == Vec2{1, 1});
    CHECK(device.draws.front().vertices.front().color == Color::rgba(0, 0, 0, 150));
    SECTION("resume waits for dismissal") {
        CHECK(step(back) == PauseOutcome::Running);
        CHECK(menu.update(0.7, {}) == PauseOutcome::Resume);
    }
    SECTION("quit game offers the main menu or the desktop, taken at once") {
        REQUIRE(menu.menu().definition().items.size() == 5);
        CHECK(menu.menu().definition().items[4].text == "Quit Game");
        for (s32 i = 0; i < 4; ++i) {
            step(down);
        }
        step(select);
        // The choice stands on the dialog's parchment with no title: the main menu first,
        // then the desktop, each within the parchment's width.
        const auto& choice = menu.menu().definition();
        CHECK(choice.title.empty());
        REQUIRE(choice.items.size() == 2);
        CHECK(choice.items[0].text == "Return to Main Menu");
        CHECK(choice.items[1].text == "Quit to Desktop");
        CHECK(choice.parchmentFont);
        CHECK(choice.fades);
        CHECK(choice.x == -256);
        CHECK(choice.backdropY == 64);
        CHECK(choice.backdropWidth == 320);
        CHECK(choice.backdropHeight == 220);
        CHECK(choice.fitWidth == 320);
        for (usize i = 0; i < choice.items.size(); ++i) {
            const Rect area = menu.menu().itemArea(i);
            CHECK(area.x >= menu.menu().backdropArea().x + OptionMenu::kFitMargin);
            CHECK(area.x + area.width <=
                  menu.menu().backdropArea().x + 320 - OptionMenu::kFitMargin);
        }
        menu.update(1, {});
        CHECK(step(back) == PauseOutcome::Running);
        CHECK(menu.menu().definition().items.size() == 5); // the main page again
        CHECK(menu.menu().selection() == 4);               // Quit Game still chosen
        step(select);
        menu.update(1, {});
        CHECK(step(select) == PauseOutcome::Running); // Return to Main Menu, no question asked
        CHECK(menu.update(0.7, {}) == PauseOutcome::Title);
    }
    SECTION("quit to desktop is taken at once as well") {
        for (s32 i = 0; i < 4; ++i) {
            step(down);
        }
        step(select);
        menu.update(1, {});
        step(down);
        CHECK(step(select) == PauseOutcome::Running);
        CHECK(menu.update(0.7, {}) == PauseOutcome::Desktop);
    }
    SECTION("shop and inventory") {
        // OPTMENU_TOWER: OPT_SHOP opens init_shop(1), OPT_INVENTORY init_shop(2).
        step(down);
        step(down);
        CHECK(step(select) == PauseOutcome::Shop);
        CHECK_FALSE(menu.menu().backdropReleased());
        step(down);
        CHECK(step(select) == PauseOutcome::Inventory);
        CHECK_FALSE(menu.menu().backdropReleased());
    }
    SECTION("music under the menu") {
        // options.c 813 ducks the music every frame the menu is up; 984 lets it play on
        // the Audio page, where its slider is set.
        CHECK_FALSE(menu.musicAudible());
        step(select);
        CHECK_FALSE(menu.musicAudible());
        step(select); // settings -> audio
        CHECK(menu.musicAudible());
        step(back);
        CHECK_FALSE(menu.musicAudible());
        step(back);
        CHECK(step(back) == PauseOutcome::Running);
        CHECK(menu.update(0.7, {}) == PauseOutcome::Resume);
    }
    SECTION("shared settings") {
        step(select);
        step(select); // settings -> audio
        MenuInput left;
        left.left = true;
        step(left);
        step({});
        REQUIRE(settings.writes > 0);
        CHECK(AudioSlider::value(config.audio.musicVolume) == 127);
        step(back);
        step(back);
        CHECK(step(back) == PauseOutcome::Running);
        CHECK(menu.update(0.7, {}) == PauseOutcome::Resume);
    }
    SECTION("Game Options and Combat can be changed without leaving the live party") {
        step(select); // Settings
        step(down);
        step(select); // Game Options
        step(down);
        step(down);
        step(select); // Combat
        REQUIRE_FALSE(config.combat.autoMelee);
        step(select);
        CHECK(config.combat.autoMelee);
        CHECK(settings.writes > 0);
        step(back); // Game Options
        step(back); // Settings
        step(back); // Start menu
        CHECK(step(back) == PauseOutcome::Running);
        CHECK(menu.update(0.7, {}) == PauseOutcome::Resume);
        REQUIRE(menu.party().size() == 1);
        CHECK(menu.party()[0].player == 2);
        CHECK(menu.party()[0].save.gold == 123);
    }
    SECTION("character management returns to party selection") {
        step(down);
        CHECK(step(select) == PauseOutcome::Manage);
        CHECK_FALSE(menu.menu().backdropReleased());
        REQUIRE_FALSE(menu.party()[0].slot.has_value());
        CHECK_FALSE(party[0].slot.has_value());
        CHECK(menu.party()[0].save.gold == 123);
    }
    menu.close();
    CHECK_FALSE(menu.isOpen());
}

TEST_CASE("level abort uses the retail parchment dialog without character-file warnings",
          "[pause][assets]") {
    test::FakeRenderDevice device;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    GameServices context;
    context.unpackedRoot = root;
    context.strings = &strings;
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0, nullptr, &world));
    // A level's menu: its settings and Quit Level, back to the tower, nothing more.
    REQUIRE(menu.menu().definition().items.size() == 2);
    CHECK(menu.menu().definition().items[0].text == strings.get("pause.settings"));
    CHECK(menu.menu().definition().items[1].text == strings.get("pause.quitLevel"));
    MenuInput down;
    down.down = true;
    MenuInput select;
    select.select = true;
    menu.update(1.0 / 60, down);
    menu.update(1.0 / 60, select);
    const auto& definition = menu.menu().definition();
    CHECK(definition.title == "Abort Level?");
    // Yes stands over No, and the dialog opens on No; both smaller than the question.
    REQUIRE(definition.items.size() == 2);
    CHECK(definition.items[0].text == "Yes");
    CHECK(definition.items[1].text == "No");
    CHECK(menu.menu().selection() == 1);
    CHECK(definition.scale == OptionMenu::kDialogRowScale);
    CHECK(definition.scale < definition.titleScale);
    CHECK(definition.body.empty());
    CHECK(definition.playerLabel.empty());
    CHECK_FALSE(definition.prompts);
    CHECK(definition.parchmentFont);
    CHECK(definition.colors.off.r == 92);
    CHECK(definition.colors.off.g == 26);
    CHECK(definition.colors.off.b == 3);
    CHECK(definition.backdropY == 64);
    CHECK(definition.backdropWidth == 320);
    CHECK(definition.backdropHeight == 220);
    menu.update(1, {});
    CHECK(menu.menu().iconY() == menu.menu().itemY(1) + menu.menu().lineHeight() / 2);
    CHECK(menu.update(1.0 / 60, select) == PauseOutcome::Running); // default No
    // The main page again, Quit Level still chosen, as retail's menu stack leaves it.
    REQUIRE(menu.menu().definition().items.size() == 2);
    CHECK(menu.menu().definition().items[1].text == strings.get("pause.quitLevel"));
    CHECK(menu.menu().selection() == 1);
    menu.update(1.0 / 60, select);
    CHECK(menu.menu().definition().title == "Abort Level?");
    menu.update(1, {});
    MenuInput up;
    up.up = true;
    menu.update(1.0 / 60, up);
    const auto outcome = menu.update(1.0 / 60, select);
    CHECK(
        (outcome == PauseOutcome::ReturnTower || menu.update(1, {}) == PauseOutcome::ReturnTower));
}

/** An imported level that says whether it is its game's tower, and nothing else. */
class ImportedPlace final : public ImportedLevel {
public:
    explicit ImportedPlace(bool tower) : m_tower(tower) {}
    bool isTower() const override { return m_tower; }
    void capturePresentation() override {}
    void update(f32 /*seconds*/, bool /*stopped*/) override {}
    void draw(RenderDevice& /*device*/, const Mat4& /*clip*/, const WorldCamera& /*camera*/,
              TreeModel::Pass /*pass*/, f32 /*alpha*/) const override {}

private:
    bool m_tower;
};

TEST_CASE("an imported game's tower is quit from as ours is, its levels as levels",
          "[pause][assets]") {
    test::FakeRenderDevice device;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    const auto root = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    const auto imported = [&](LevelWorld& world, bool tower) {
        CollisionTriangle floor;
        floor.normal = {0, 1, 0};
        floor.vertices = {{{-20, 0, -20}, {0, 0, 20}, {20, 0, -20}}};
        WorldCollision collision;
        collision.build({floor});
        LevelRef reference;
        reference.realmId = -1; // an imported level's realm is never the base tower's
        reference.name = "imported";
        const bool loaded = world.loadImported(
            device, root, reference, WorldLayout::fromDecoded({}, {}, {-20, 0, -20}, {20, 30, 20}),
            std::move(collision), std::make_shared<ImportedPlace>(tower));
        REQUIRE(loaded);
    };
    GameServices context;
    context.unpackedRoot = root;
    context.strings = &strings;
    const std::array party{PartyMember{}};
    MenuInput down;
    down.down = true;
    MenuInput select;
    select.select = true;

    LevelWorld level;
    imported(level, false);
    CHECK_FALSE(level.isImportedTower());
    PauseMenu inLevel;
    REQUIRE(inLevel.open(device, context, party, 0, nullptr, &level));
    REQUIRE(inLevel.menu().definition().items.size() == 2);
    CHECK(inLevel.menu().definition().title == strings.get("pause.game"));
    CHECK(inLevel.menu().definition().items[1].text == strings.get("pause.quitLevel"));

    LevelWorld tower;
    imported(tower, true);
    CHECK(tower.isImportedTower());
    CHECK_FALSE(tower.isTower());
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0, nullptr, &tower));
    // No level to quit, and none of the base tower's party and shop pages.
    REQUIRE(menu.menu().definition().items.size() == 2);
    CHECK(menu.menu().definition().title == strings.get("pause.tower"));
    CHECK(menu.menu().definition().items[0].text == strings.get("pause.settings"));
    CHECK(menu.menu().definition().items[1].text == strings.get("pause.quit"));
    menu.update(1.0 / 60, down);
    menu.update(1.0 / 60, select);
    // Quit Game's choice, as in the base tower: the main menu or the desktop.
    REQUIRE(menu.menu().definition().items.size() == 2);
    CHECK(menu.menu().definition().items[0].text == strings.get("pause.returnMainMenu"));
    CHECK(menu.menu().definition().items[1].text == strings.get("menu.quitDesktop"));
    menu.update(1, {});
    const auto outcome = menu.update(1.0 / 60, select);
    CHECK((outcome == PauseOutcome::Title || menu.update(1, {}) == PauseOutcome::Title));
}

TEST_CASE("the secret world cannot be quit from its menu", "[pause][assets]") {
    // options.c 1462: OPT_QUITLEVEL's value is -1 (greyed) while sMusicTrackHi is 12.
    test::FakeRenderDevice device;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    const auto root = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    // A level of the secret realm that is not unpacked: the world keeps the reference.
    LevelRef secret;
    secret.realm = "SECRET";
    secret.realmId = LevelRef::kSecretRealm;
    secret.name = "S1";
    secret.directory = "LEVELS/LEVELS1-absent";
    LevelWorld world;
    REQUIRE_FALSE(world.load(device, root, secret));
    REQUIRE(world.ref().isSecret());
    GameServices context;
    context.unpackedRoot = root;
    context.strings = &strings;
    const std::array party{PartyMember{}};
    PauseMenu menu;
    REQUIRE(menu.open(device, context, party, 0, nullptr, &world));
    const auto& items = menu.menu().definition().items;
    REQUIRE(items.size() == 2);
    CHECK(items[0].text == strings.get("pause.settings"));
    CHECK(items[0].enabled);
    CHECK(items[1].text == strings.get("pause.quitLevel"));
    CHECK_FALSE(items[1].enabled);
    MenuInput down;
    down.down = true;
    menu.update(1.0 / 60, down);
    CHECK(menu.menu().selection() == 0); // the greyed row is skipped: nowhere else to go
}
} // namespace

namespace {
/** The services an online game's scroll is opened with, in the shipped words. */
struct OnlineScroll {
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    GameServices context;
    PauseMenu menu;
    OnlineScroll() {
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        context.config = &config;
        context.strings = &strings;
        context.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    }
    /** One update of a sixtieth of a second, a press or two held. */
    PauseOutcome press(bool down, bool select, bool back = false) {
        MenuInput input;
        input.down = down;
        input.select = select;
        input.back = back;
        return menu.update(1.0 / 60, input);
    }
    std::vector<std::string> rows() const {
        std::vector<std::string> texts;
        for (const MenuItem& item : menu.menu().definition().items) {
            texts.push_back(item.text);
        }
        return texts;
    }
};

/** A level of the castle that is not unpacked: the world keeps the reference, which is all the
 * scroll reads of it. */
LevelRef castleLevel() {
    LevelRef level;
    level.realm = "CASTLE";
    level.realmId = 1;
    level.name = "G1";
    level.directory = "LEVELS/LEVELG1-absent";
    return level;
}

/** The tower, not unpacked either. */
LevelRef absentTower() {
    LevelRef tower = LevelRef::tower();
    tower.directory = "LEVELS/LEVELL1-absent";
    return tower;
}
} // namespace

TEST_CASE("an online game's scroll offers its settings, the Tower's shop, a save once there is "
          "one and a way out",
          "[pause][online-pause][assets]") {
    OnlineScroll f;
    LevelWorld tower;
    REQUIRE_FALSE(tower.load(f.device, f.context.unpackedRoot, absentTower()));
    const std::vector<std::string> towerRows{"Settings", "Shop", "Save Progress", "Leave Game"};
    const std::vector<std::string> otherRows{"Settings", "Save Progress", "Leave Game"};
    REQUIRE(f.menu.openOnline(f.device, f.context, {.controlsPlayer = -1, .canShop = true}, nullptr,
                              &tower));
    CHECK(f.rows() == towerRows);
    CHECK(f.menu.menu().definition().items[1].enabled);
    f.menu.close();
    REQUIRE(f.menu.openOnline(f.device, f.context,
                              {.seat = 2, .canSave = false, .controlsPlayer = 2, .canShop = false},
                              nullptr, &tower));
    const auto& definition = f.menu.menu().definition();
    CHECK(definition.title == "Tower Menu");
    CHECK(definition.playerLabel == "PLAYER: 3");
    CHECK(f.rows() == towerRows);
    CHECK_FALSE(f.menu.menu().definition().items[1].enabled);
    CHECK_FALSE(f.menu.menu().definition().items[2].enabled);
    CHECK(f.menu.party().empty());
    f.press(true, false);
    CHECK(f.menu.menu().selection() == 3); // the greyed shop and save are passed over
    // Completed progress to save brings the row in; the cursor stays where it is.
    f.menu.setSaveAvailable(true);
    CHECK(f.menu.menu().definition().items[2].enabled);
    CHECK(f.menu.menu().selection() == 3);
    // The title and rows follow the stage the game moves on to, Leave Game still chosen.
    LevelWorld world;
    REQUIRE_FALSE(world.load(f.device, f.context.unpackedRoot, castleLevel()));
    f.menu.followLevel(&world);
    CHECK(f.menu.menu().definition().title == "Game Menu");
    CHECK(f.rows() == otherRows);
    CHECK(f.menu.menu().selection() == 2);
    // Between stages, in the shop or while the next loads, there is no tower either.
    f.menu.followLevel(nullptr);
    CHECK(f.menu.menu().definition().title == "Game Menu");
    CHECK(f.rows() == otherRows);
    f.menu.followLevel(&tower);
    CHECK(f.menu.menu().definition().title == "Tower Menu");
    CHECK(f.rows() == towerRows);
    CHECK(f.menu.menu().selection() == 3);
    // Saving keeps the scroll up, unburnt; the game says how it went.
    f.press(true, false);
    CHECK(f.menu.menu().selection() == 0);
    f.press(true, false);
    CHECK(f.menu.menu().selection() == 2);
    CHECK(f.press(false, true) == PauseOutcome::SaveProgress);
    CHECK(f.menu.isOpen());
    CHECK(f.menu.leaving() == PauseOutcome::Running);
    CHECK_FALSE(f.menu.menu().closing());
    CHECK(f.press(false, false) == PauseOutcome::Running);
    f.menu.setShopAvailable(true);
    CHECK(f.menu.menu().definition().items[1].enabled);
    CHECK(f.menu.menu().selection() == 2);
    f.press(true, false);
    f.press(true, false);
    f.press(true, false);
    REQUIRE(f.menu.menu().selection() == 1);
    CHECK(f.press(false, true) == PauseOutcome::Shop);
    CHECK(f.menu.isOpen());
    CHECK(f.menu.leaving() == PauseOutcome::Running);
    CHECK_FALSE(f.menu.menu().closing());
    f.menu.setShopAvailable(false);
    CHECK_FALSE(f.menu.menu().definition().items[1].enabled);
    CHECK(f.menu.menu().selection() == 2);
    CHECK(f.press(false, true) == PauseOutcome::SaveProgress);
}

TEST_CASE("the pause scroll's rows keep to its parchment, online as in the tower",
          "[pause][online-pause][assets]") {
    OnlineScroll f;
    const auto onParchment = [&] {
        const OptionMenu& shown = f.menu.menu();
        const f32 writing = shown.backdropArea().right() - static_cast<f32>(OptionMenu::kFitMargin);
        for (usize i = 0; i < shown.definition().items.size(); ++i) {
            CAPTURE(shown.definition().items[i].text);
            CHECK(shown.itemArea(i).x >= shown.backdropArea().x);
            CHECK(shown.itemArea(i).right() <= writing);
        }
    };
    // The tower's rows, Manage Character the longest, stand at their full size.
    const std::array party{PartyMember{}};
    REQUIRE(f.menu.open(f.device, f.context, party, 0));
    REQUIRE(f.rows().size() == 5);
    CHECK(f.menu.menu().definition().scale == 1.0f);
    CHECK(f.menu.menu().definition().cursorScale == 1.0f);
    onParchment();
    f.menu.close();
    // Online the rows stand at their full size too, greyed or not, in the tower or a level.
    for (const bool canSave : {false, true}) {
        CAPTURE(canSave);
        REQUIRE(f.menu.openOnline(f.device, f.context, {.canSave = canSave}));
        REQUIRE(f.rows().size() == 3);
        const auto& definition = f.menu.menu().definition();
        CHECK(definition.scale == 1.0f);
        CHECK(definition.cursorScale == definition.scale);
        onParchment();
        f.menu.close();
    }
    LevelWorld tower;
    REQUIRE_FALSE(tower.load(f.device, f.context.unpackedRoot, absentTower()));
    for (const bool canShop : {false, true}) {
        CAPTURE(canShop);
        REQUIRE(f.menu.openOnline(f.device, f.context, {.canSave = true, .canShop = canShop},
                                  nullptr, &tower));
        REQUIRE(f.rows().size() == 4);
        const auto& definition = f.menu.menu().definition();
        CHECK(definition.scale == 1.0f);
        CHECK(definition.cursorScale == definition.scale);
        onParchment();
        f.menu.close();
    }
    LevelWorld world;
    REQUIRE_FALSE(world.load(f.device, f.context.unpackedRoot, castleLevel()));
    REQUIRE(f.menu.openOnline(f.device, f.context, {}, nullptr, &world));
    CHECK(f.menu.menu().definition().title == "Game Menu");
    onParchment();
    f.menu.close();
    for (const char* chosen : {"Save Progress", "Leave Game"}) {
        CAPTURE(chosen);
        REQUIRE(f.menu.openOnline(f.device, f.context, {.canSave = true, .canShop = true}, nullptr,
                                  &tower));
        while (f.rows().at(static_cast<usize>(f.menu.menu().selection())) != chosen) {
            REQUIRE(f.menu.menu().selection() < 3);
            f.press(true, false);
        }
        f.menu.followLevel(&world);
        REQUIRE(f.rows().size() == 3);
        CHECK(f.rows().at(static_cast<usize>(f.menu.menu().selection())) == chosen);
        f.menu.followLevel(&tower);
        REQUIRE(f.rows().size() == 4);
        CHECK(f.rows().at(static_cast<usize>(f.menu.menu().selection())) == chosen);
        f.menu.close();
    }
}

TEST_CASE("an online game's scroll asks before leaving, and its resume starts as it burns",
          "[pause][online-pause][assets]") {
    OnlineScroll f;
    const auto openOnLeave = [&] {
        REQUIRE(f.menu.openOnline(f.device, f.context, {.seat = 0, .canSave = true}));
        f.press(true, false);
        f.press(true, false);
        REQUIRE(f.press(false, true) == PauseOutcome::Running);
        REQUIRE(f.menu.askingToLeave());
        f.menu.update(1, {}); // the dialog fades in
    };
    openOnLeave();
    const auto& dialog = f.menu.menu().definition();
    CHECK(dialog.title == "Leave the online game?");
    CHECK(f.rows() == std::vector<std::string>{"Return to Main Menu", "Quit to Desktop"});
    CHECK(dialog.backdropWidth == 320);
    // Back returns to the main page, Leave Game still chosen.
    CHECK(f.press(false, false, true) == PauseOutcome::Running);
    CHECK_FALSE(f.menu.askingToLeave());
    CHECK(f.rows().size() == 3);
    CHECK(f.menu.menu().selection() == 2);
    // Either way out is taken once the scroll has burnt away.
    f.press(false, true);
    f.menu.update(1, {});
    CHECK(f.press(false, true) == PauseOutcome::Running);
    CHECK(f.menu.leaving() == PauseOutcome::Title);
    CHECK_FALSE(f.menu.askingToLeave());
    CHECK(f.menu.update(1, {}) == PauseOutcome::Title);
    f.menu.close();
    openOnLeave();
    f.press(true, false);
    CHECK(f.press(false, true) == PauseOutcome::Running);
    CHECK(f.menu.leaving() == PauseOutcome::Desktop);
    CHECK(f.menu.update(1, {}) == PauseOutcome::Desktop);
    f.menu.close();
    // Back on the main page resumes: the game knows at once, while the scroll burns 42 ticks.
    REQUIRE(f.menu.openOnline(f.device, f.context, {}));
    CHECK(f.menu.leaving() == PauseOutcome::Running);
    CHECK(f.press(false, false, true) == PauseOutcome::Running);
    CHECK(f.menu.leaving() == PauseOutcome::Resume);
    CHECK(f.menu.menu().closing());
    CHECK(f.menu.update(0.5, {}) == PauseOutcome::Running);
    CHECK(f.menu.update(0.2, {}) == PauseOutcome::Resume);
}

TEST_CASE("an online game's settings list only each player's own, and offline ones every row",
          "[pause][online-pause][settings][assets]") {
    OnlineScroll f;
    const auto gameOptions = [&] {
        REQUIRE(f.press(false, true) == PauseOutcome::Running); // Settings
        REQUIRE(f.menu.settings().page() == SettingsMenu::Page::Root);
        f.press(true, false);
        f.press(false, true);
        REQUIRE(f.menu.settings().page() == SettingsMenu::Page::Game);
        std::vector<std::string> texts;
        for (const MenuItem& item : f.menu.settings().menu().definition().items) {
            texts.push_back(item.text);
        }
        return texts;
    };
    REQUIRE(f.menu.openOnline(f.device, f.context, {.controlsPlayer = 1}));
    CHECK(gameOptions() == std::vector<std::string>{"Combat", "Auto-Save"});
    // Leaving from the settings burns the scroll away and resumes.
    f.menu.resume();
    CHECK(f.menu.leaving() == PauseOutcome::Resume);
    CHECK(f.menu.menu().closing());
    CHECK(f.menu.update(0.7, {}) == PauseOutcome::Resume);
    f.menu.close();
    const std::array party{PartyMember{}};
    REQUIRE(f.menu.open(f.device, f.context, party, 0));
    const auto offline = gameOptions();
    REQUIRE_FALSE(offline.empty());
    CHECK(offline.front() == "Difficulty");
}

TEST_CASE("a preloaded scroll opens and closes without reading its art again",
          "[pause][online-pause][assets]") {
    OnlineScroll f;
    REQUIRE(f.menu.preload(f.device, f.context));
    CHECK(f.menu.preloaded());
    CHECK(f.menu.artLoads() == 1);
    CHECK_FALSE(f.menu.isOpen());
    const auto created = f.device.texturesCreated;
    for (s32 opening = 0; opening < 2; ++opening) {
        CAPTURE(opening);
        REQUIRE(f.menu.openOnline(f.device, f.context, {}));
        CHECK(f.menu.arrowBound());
        CHECK(f.menu.menu().definition().title == "Game Menu"); // opened in the shop
        f.menu.close();
    }
    CHECK(f.menu.artLoads() == 1);
    CHECK(f.device.texturesCreated == created);
    // It still burns away as it resumes.
    REQUIRE(f.menu.openOnline(f.device, f.context, {}));
    f.press(false, false, true);
    CHECK(f.menu.menu().closing());
    CHECK(f.menu.update(0.7, {}) == PauseOutcome::Resume);
    f.menu.close();
    CHECK(f.menu.artLoads() == 1);
    f.menu.releaseArt();
    CHECK_FALSE(f.menu.preloaded());
    REQUIRE(f.menu.openOnline(f.device, f.context, {}));
    CHECK(f.menu.artLoads() == 2);
    f.menu.close();
}
