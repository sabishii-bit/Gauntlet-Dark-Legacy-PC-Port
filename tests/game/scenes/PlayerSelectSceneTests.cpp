#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/SoundSet.h"
#include "engine/assets/StringTable.h"
#include "engine/assets/TextureSet.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundClip.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/platform/Input.h"

#include "FakeRenderDevice.h"
#include "FakeSoundtracks.h"
#include "LogCapture.h"
#include "TestSupport.h"
#include "game/audio/MenuSoundtracks.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/scenes/PlayerSelectScene.h"
#include "game/scenes/TitleScene.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace {

using namespace gdl;
using namespace gdl::game;

std::filesystem::path unpackedRoot() {
    return test::assetOrSkip("SELECT/textures.ngc").parent_path().parent_path();
}

struct Fixture {
    GameConfig config;
    StringTable strings;

    explicit Fixture(std::string_view scratch) {
        config.save.directory = test::scratchDirectory(scratch).string();
        config.save.slots = 4;
        strings.load(test::dataDirectory() / "text", config.text.language);
    }

    GameServices context(std::filesystem::path root = unpackedRoot(),
                         SoundPlayer* sounds = nullptr) const {
        GameServices out;
        out.config = &config;
        out.strings = &strings;
        out.sounds = sounds;
        out.unpackedRoot = std::move(root);
        return out;
    }
};

constexpr f32 kTone = 0.25f;          ///< how loud the test's soundtracks' music is
constexpr usize kSettleFrames = 1000; ///< past a stopped voice's fade at 48 kHz
constexpr usize kListenFrames = 4800; ///< what a test listens to at a time
constexpr usize kDrainChunks = 60;    ///< six seconds of kListenFrames: past a menu's own sounds

/** The next `frames` `player` mixes on `mixer`. */
std::vector<f32> mixed(AudioMixer& mixer, SoundPlayer& player, usize frames = kListenFrames) {
    std::vector<f32> out(frames * 2, 0.0f);
    mixer.mix(out);
    player.update();
    return out;
}

/** Mixes on until the title menu's own sounds have ended, so only music has voices. */
void drain(AudioMixer& mixer, SoundPlayer& player) {
    for (usize chunk = 0; chunk < kDrainChunks; ++chunk) {
        mixed(mixer, player);
    }
}

/** The value of every sample in `out`, or -1 where they differ. */
f32 level(const std::vector<f32>& out) {
    return std::ranges::all_of(out, [&](f32 sample) { return sample == out.front(); }) ? out.front()
                                                                                       : -1.0f;
}

/** The first `frames` of S_SELECTMUS played alone. */
std::vector<f32> selectMusicAlone(const std::filesystem::path& root, usize frames = kListenFrames) {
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

PlayerSelectScene::Inputs nobody() {
    return {};
}

PlayerSelectScene::Inputs player(s32 index, bool select, bool back = false, bool start = false,
                                 bool right = false) {
    PlayerSelectScene::Inputs inputs{};
    inputs[static_cast<usize>(index)].select = select;
    inputs[static_cast<usize>(index)].back = back;
    inputs[static_cast<usize>(index)].start = start;
    inputs[static_cast<usize>(index)].right = right;
    return inputs;
}

TEST_CASE("letterboxed mouse loads a character and creates another in only its hovered lane",
          "[select][mouse][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-mouse");
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    CharacterSave saved;
    saved.name = "MOUSE";
    saved.gold = 321;
    REQUIRE(slots.write(0, saved));
    const auto context = f.context(); // Missing retail assets must skip outside REQUIRE.
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    const auto transform = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    scene.render(device, projection, 640, 448);
    const auto pointerAt = [&](const Rect& area, bool click = true, bool back = false,
                               f32 scroll = 0) {
        const auto clip =
            transform * Vec4{area.x + area.width / 2, area.y + area.height / 2, 0.5f, 1};
        MenuInput input;
        input.pointer = (Vec2{clip} + Vec2{1}) / 2.0f;
        input.pointerNormalized = true;
        input.pointerPressed = click;
        input.pointerBack = back;
        input.pointerScroll = scroll;
        PlayerSelectScene::Inputs inputs;
        inputs.fill(input); // every device read carries the same physical pointer
        return scene.step(1, inputs);
    };
    pointerAt(scene.lane(0).menu().itemArea(1));
    REQUIRE(scene.lane(0).state() == SelectLane::State::LoadPick);
    CHECK_FALSE(scene.lane(1).active());
    CHECK_FALSE(scene.lane(2).active());
    CHECK_FALSE(scene.lane(3).active());
    pointerAt(scene.lane(0).menu().itemArea(0));
    REQUIRE(scene.lane(0).state() == SelectLane::State::Loading);
    scene.step(SelectLane::kOperationStepTicks * 3, nobody());
    scene.step(SelectLane::kNoticeTicks, nobody());
    REQUIRE(scene.lane(0).state() == SelectLane::State::ClassPick);
    CHECK(scene.lane(0).save().name == "MOUSE");
    CHECK(scene.lane(0).save().gold == 321);
    pointerAt({270, 90, 20, 20});
    REQUIRE(scene.lane(2).state() == SelectLane::State::TopMenu);
    CHECK_FALSE(scene.lane(1).active());
    CHECK_FALSE(scene.lane(3).active());
    pointerAt(scene.lane(2).menu().itemArea(0));
    REQUIRE(scene.lane(2).state() == SelectLane::State::NameEntry);
    CHECK(scene.lane(2).nameEntry().name().empty());
    Input keyboard;
    keyboard.addTypedChar('c');
    scene.step(1, scene.readInputs(keyboard));
    keyboard.beginPoll();
    keyboard.setKey(Key::Enter, true);
    scene.step(1, scene.readInputs(keyboard));
    scene.step(NameEntry::kFlashTicks + 1, nobody());
    REQUIRE(scene.lane(2).state() == SelectLane::State::ClassPick);
    CHECK(scene.lane(2).save().name == "C");
    CHECK(scene.lane(0).save().name == "MOUSE");
    pointerAt({270, 90, 20, 20}, false, false, 1);
    CHECK(scene.lane(2).pickedColor() == 1);
    CHECK(scene.lane(0).pickedColor() == 0);
    pointerAt({270, 90, 20, 20}, false, false, -1);
    CHECK(scene.lane(2).pickedColor() == 0);
    pointerAt({-40, 90, 20, 20}, false, false, 1);
    CHECK(scene.lane(0).pickedColor() == 0);
    CHECK(scene.lane(2).pickedColor() == 0);
    pointerAt({140, 90, 20, 20}, false, false, 1);
    CHECK_FALSE(scene.lane(1).active());
    pointerAt({270, 90, 20, 20}, false, true);
    CHECK(scene.lane(2).state() == SelectLane::State::TopMenu);
    CHECK(scene.lane(0).state() == SelectLane::State::ClassPick);
    CHECK(scene.lane(0).slotInUse() == 0);
    pointerAt({-40, 90, 20, 20}, false, true);
    CHECK(scene.lane(0).state() == SelectLane::State::ClassPick);
}

TEST_CASE("a drag on a lane's file bar keeps the pointer past the lane's edge and scrolls only "
          "that lane",
          "[game][select][mouse][assets]") {
    test::FakeRenderDevice device;
    Fixture f("select-scene-file-bar");
    f.config.save.slots = 99;
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    CharacterSave saved;
    saved.name = "SAVED";
    REQUIRE(slots.write(0, saved));
    const auto context = f.context(); // Missing retail assets must skip outside REQUIRE.
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 1));
    scene.step(1, player(2, false, false, true));
    REQUIRE(scene.lane(2).state() == SelectLane::State::TopMenu);
    scene.step(1, player(1, true)); // Load, preselected once a file is saved
    REQUIRE(scene.lane(1).state() == SelectLane::State::LoadPick);
    REQUIRE(scene.lane(1).menu().scrolls());
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    const auto transform = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    scene.render(device, projection, 640, 448);
    const auto pointerAt = [&](Vec2 at, bool press, bool held) {
        const auto clip = transform * Vec4{at.x, at.y, 0.5f, 1};
        MenuInput input;
        input.pointer = (Vec2{clip} + Vec2{1}) / 2.0f;
        input.pointerNormalized = true;
        input.pointerPressed = press;
        input.pointerHeld = held;
        PlayerSelectScene::Inputs inputs;
        inputs.fill(input); // every device read carries the same physical pointer
        scene.step(1, inputs);
    };
    const Rect bar = scene.lane(1).menu().scrollBarArea();
    REQUIRE(bar.x + bar.width <= static_cast<f32>(scene.lane(2).x()));
    const s32 otherSelection = scene.lane(2).menu().selection();
    const Rect otherRow = scene.lane(2).menu().itemArea(otherSelection == 0 ? 1 : 0);
    pointerAt({bar.x + bar.width / 2, bar.y + bar.height / 2}, true, true);
    REQUIRE(scene.lane(1).menu().dragging());
    // Held over the next lane's other row, the pointer still drags the bar.
    const Vec2 over{otherRow.x + otherRow.width / 2, otherRow.y + otherRow.height / 2};
    pointerAt(over, false, true);
    CHECK(scene.lane(1).menu().dragging());
    CHECK(scene.lane(1).menu().scroll() > 0);
    CHECK(scene.lane(2).menu().selection() == otherSelection);
    pointerAt({over.x, bar.y + bar.height}, false, true);
    CHECK(scene.lane(1).menu().scroll() ==
          scene.lane(1).menu().columnCount() - scene.lane(1).menu().windowRows());
    pointerAt(over, false, true);
    CHECK(scene.lane(2).menu().selection() == otherSelection);
    // Let go, the pointer belongs to the lane it is over again.
    pointerAt(over, false, false);
    CHECK_FALSE(scene.lane(1).menu().dragging());
    pointerAt({over.x + OptionMenu::kHoverMotion + 1, over.y}, false, false);
    CHECK(scene.lane(2).menu().selection() != otherSelection);
}

/** This machine's devices as the game's loop gathers them for one tick: each render frame's poll
 * is added into the update's input, which the tick reads and then clears. */
struct DevicePolls {
    Input window; ///< what one render frame's poll saw
    Input update; ///< what the next tick reads: every poll since the last tick
    PadSnapshot pad;

    /** One render frame with the pointer at `at`, normalized to the window, and `notches` of
     * wheel, upward positive. */
    void poll(Vec2 at, f32 notches = 0) {
        window.beginPoll();
        window.setPad(0, pad);
        window.setPointer({at.x, at.y, true, false});
        if (notches != 0) {
            window.scrollPointer(notches);
            window.latchKey(notches > 0 ? Key::ScrollUp : Key::ScrollDown);
        }
        update.accumulate(window);
    }

    /** One tick of `scene` on what the polls since the last gathered. */
    void tick(PlayerSelectScene& scene) {
        scene.step(1, scene.readInputs(update));
        update.beginPoll();
    }
};

TEST_CASE("the wheel turns a lane's long file list a file a notch under the pointer, read from "
          "the devices",
          "[game][select][mouse][list-navigation][assets]") {
    // Player 1 on a pad with the keyboard no one's, as on the machine the report came from, or
    // on the keyboard; the lane turned is the last of one to four.
    const bool keyboard = GENERATE(false, true);
    const bool saveList = GENERATE(true, false);
    const s32 players = GENERATE(1, 2, 3, 4);
    const bool overBar = GENERATE(false, true);
    CAPTURE(keyboard, saveList, players, overBar);
    constexpr usize kSavedFiles = 40;
    constexpr usize kOwnFile = 20; ///< the lane's character's, so its lists open mid-column
    constexpr s32 kNotches = 3;
    test::FakeRenderDevice device;
    Fixture f("select-scene-wheel-devices");
    f.config.save.slots = 99;
    f.config.controls[0].device = keyboard ? "keyboard" : "test-pad";
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    for (usize slot = 0; slot < kSavedFiles; ++slot) {
        CharacterSave saved;
        saved.name = std::format("F{}", slot);
        REQUIRE(slots.write(slot, saved));
    }
    const s32 lane = players - 1;
    std::vector<PartyMember> party;
    for (s32 member = 0; member < players; ++member) {
        CharacterSave playing;
        playing.name = std::format("P{}", member);
        const usize own = member == lane ? kOwnFile : kSavedFiles - 1 - static_cast<usize>(member);
        party.push_back(PartyMember{member, playing, own});
    }
    const auto context = f.context(); // Missing retail assets must skip outside REQUIRE.
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, lane, party, true));
    REQUIRE(scene.lane(lane).state() == SelectLane::State::SaveMenu);
    const auto press = [&](bool up, bool down, bool select) {
        PlayerSelectScene::Inputs inputs{};
        inputs[static_cast<usize>(lane)].up = up;
        inputs[static_cast<usize>(lane)].down = down;
        inputs[static_cast<usize>(lane)].select = select;
        scene.step(1, inputs);
    };
    if (saveList) {
        press(false, true, false); // Done round to Save
    } else {
        press(true, false, false); // Done up to Quit, then Load
        press(true, false, false);
    }
    press(false, false, true);
    REQUIRE(scene.lane(lane).state() ==
            (saveList ? SelectLane::State::SavePick : SelectLane::State::LoadPick));
    const OptionMenu& menu = scene.lane(lane).menu();
    REQUIRE(menu.scrolls());
    REQUIRE(menu.selection() == static_cast<s32>(kOwnFile));

    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    const auto transform = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    scene.render(device, projection, 640, 448);
    const auto normalized = [&](Vec2 at) {
        const auto clip = transform * Vec4{at.x, at.y, 0.5f, 1};
        return (Vec2{clip} / clip.w + Vec2{1}) / 2.0f;
    };
    DevicePolls devices;
    devices.pad.connected = true;
    devices.pad.guid = "test-pad";
    // The pointer comes to rest over a row below the selection, which it chooses, or on the bar.
    const s32 pointed = menu.scroll() + menu.windowRows() - 2;
    const Rect area = overBar ? menu.scrollBarArea() : menu.itemArea(static_cast<usize>(pointed));
    const Vec2 rest{area.x + area.width / 2, area.y + area.height / 2};
    devices.poll(normalized(rest));
    devices.tick(scene);
    const s32 chosen = overBar ? static_cast<s32>(kOwnFile) : pointed;
    REQUIRE(menu.selection() == chosen);
    const s32 first = menu.scroll();
    // A hand on the mouse moves it a little as the wheel turns: further than the pointer must
    // move to choose, not off the row it points at.
    const Vec2 nudged = rest + Vec2{0, OptionMenu::kHoverMotion + 1};
    for (s32 notch = 1; notch <= kNotches; ++notch) {
        devices.poll(normalized(rest), -1);
        devices.tick(scene);
        CHECK(menu.selection() == chosen + notch);
        CHECK(menu.scroll() == first + notch);
        devices.poll(normalized(nudged));
        devices.tick(scene);
        devices.poll(normalized(rest));
        devices.tick(scene);
        CHECK(menu.selection() == chosen + notch);
        CHECK(menu.scroll() == first + notch);
    }
    // A display faster than the ticks shows frames no tick follows: their notches wait for one.
    devices.poll(normalized(rest), kNotches);
    devices.poll(normalized(rest));
    devices.tick(scene);
    CHECK(menu.selection() == chosen);
    CHECK(menu.scroll() == first);
}

TEST_CASE("the select screen refuses to open without unpacked data", "[game][select]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-empty");
    const auto context = f.context(test::scratchDirectory("select-none"));
    PlayerSelectScene scene;
    REQUIRE_FALSE(scene.open(device, context, 0));
    REQUIRE_FALSE(scene.isOpen());
}

TEST_CASE("a remapped mouse click joins only the pointed character lane",
          "[game][select][mouse][assets]") {
    test::FakeRenderDevice device;
    Fixture f("select-mapped-mouse");
    f.config.controls[0].customized = true;
    f.config.controls[0].menu.select = {Key::MouseLeft};
    f.config.controls[0].menu.start = {Key::MouseLeft};
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    const auto transform = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    scene.render(device, projection, 640, 448);
    const auto clip = transform * Vec4{280, 100, 0.5f, 1};
    Input input;
    input.setKey(Key::MouseLeft, true);
    input.setPointer({(clip.x / clip.w + 1) / 2, (clip.y / clip.w + 1) / 2, true, true});
    scene.step(1, scene.readInputs(input));
    CHECK(scene.lane(0).state() == SelectLane::State::TopMenu);
    CHECK(scene.lane(2).state() == SelectLane::State::TopMenu);
    CHECK_FALSE(scene.lane(1).active());
    CHECK_FALSE(scene.lane(3).active());
    input.beginPoll();
    scene.step(1, scene.readInputs(input));
    CHECK(scene.lane(0).state() == SelectLane::State::TopMenu);
    CHECK(scene.lane(2).state() == SelectLane::State::TopMenu);
}

TEST_CASE("controller players can type names without steering other lanes",
          "[game][select][multiplayer][assets]") {
    test::FakeRenderDevice device;
    Fixture f("select-controller-typing");
    f.config.controls[0].device = "test-pad";
    f.config.controls[1].device = "keyboard";
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    scene.step(1, player(1, false, false, true));
    scene.step(1, player(1, true));
    scene.step(1, player(0, true)); // most recently opened name field takes typing focus

    Input raw;
    PadSnapshot pad;
    pad.connected = true;
    pad.guid = "test-pad";
    raw.setPad(0, pad);
    raw.setKey(Key::W, true);
    raw.setKey(Key::A, true);
    raw.setKey(Key::Space, true);
    for (const char letter : std::string_view("wa 2")) {
        raw.addTypedChar(static_cast<u32>(letter));
    }
    auto inputs = scene.readInputs(raw);
    CHECK(inputs[0].typed == "wa 2");
    for (s32 index = 0; index < PlayerSelectScene::kLaneCount; ++index) {
        CHECK_FALSE(inputs[static_cast<usize>(index)].any());
        if (index != 0) {
            CHECK(inputs[static_cast<usize>(index)].typed.empty());
        }
    }
    scene.step(1, inputs);
    CHECK(scene.lane(0).nameEntry().name() == "WA_2");
    CHECK(scene.lane(1).nameEntry().name().empty());

    raw.beginPoll();
    raw.setKey(Key::W, false);
    raw.setKey(Key::A, false);
    raw.setKey(Key::Space, false);
    raw.setKey(Key::Backspace, true);
    scene.step(1, scene.readInputs(raw));
    CHECK(scene.lane(0).nameEntry().name() == "WA_");
    raw.beginPoll();
    raw.setKey(Key::Backspace, false);
    raw.setKey(Key::Enter, true);
    inputs = scene.readInputs(raw);
    CHECK(inputs[0].select);
    CHECK_FALSE(inputs[1].select);
    CHECK_FALSE(inputs[1].start);
    scene.step(1, inputs);
    scene.step(NameEntry::kFlashTicks + 1, nobody());
    REQUIRE(scene.lane(0).state() == SelectLane::State::ClassPick);
    CHECK(scene.lane(0).save().name == "WA_"); // Enter must not reinsert the erased letter

    // Once one name finishes, the next editor can use the same physical keyboard.
    raw.beginPoll();
    raw.setKey(Key::Enter, false);
    raw.addTypedChar('b');
    scene.step(1, scene.readInputs(raw));
    CHECK(scene.lane(1).nameEntry().name() == "B");
    raw.beginPoll();
    raw.setKey(Key::Escape, true);
    scene.step(1, scene.readInputs(raw));
    CHECK(scene.lane(1).state() == SelectLane::State::TopMenu);
    CHECK(scene.lane(0).state() == SelectLane::State::ClassPick);
    CHECK(f.config.controls[0].device == "test-pad");
    CHECK(f.config.controls[1].device == "keyboard");

    raw.beginPoll();
    raw.setKey(Key::Escape, false);
    raw.setKey(Key::W, true);
    pad.buttons[static_cast<usize>(PadButton::DpadRight)] = true;
    raw.setPad(0, pad);
    inputs = scene.readInputs(raw);
    CHECK(inputs[0].right);
    CHECK_FALSE(inputs[0].up);
    CHECK(inputs[1].up);
    CHECK_FALSE(inputs[1].right);
}

TEST_CASE("character selection continues the title music at its existing playback position",
          "[select][title][music-handoff][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::assetOrSkip("TITLE/textures.ngc");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const Fixture f("select-title-music");
    const auto context = f.context(unpackedRoot(), &sounds);
    TitleScene title;
    PlayerSelectScene select;
    REQUIRE(title.open(device, context));
    const auto music = title.musicHandle();
    REQUIRE(music != kNoSound);
    SoundSet bank;
    REQUIRE(bank.load(context.unpackedRoot / "audio/SELECT"));
    const auto cue = bank.find("S_SELECTMUS");
    REQUIRE(cue);
    AudioMixer expectedMixer(48000);
    SoundPlayer expectedPlayer(expectedMixer);
    expectedPlayer.play(bank.sequence(*cue), 1, SoundCategory::Music);
    std::vector<f32> actual(9600);
    std::vector<f32> expected(9600);
    mixer.mix(actual);
    expectedMixer.mix(expected);
    REQUIRE(actual == expected);
    REQUIRE(select.open(device, context, -1, {}, false, music));
    title.releaseMusic();
    title.close();
    CHECK(sounds.isPlaying(music));
    CHECK(sounds.voiceCount() == 1);
    mixer.mix(actual);
    expectedMixer.mix(expected);
    CHECK(actual == expected);
    select.close();
    CHECK_FALSE(sounds.isPlaying(music));
}

TEST_CASE("character selection carries on the title's music of another soundtrack, and stops it "
          "as it closes",
          "[select][title][music-handoff][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::assetOrSkip("TITLE/textures.ngc");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f("select-title-soundtrack");
    f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
    test::FakeSoundtracks tracks;
    tracks.tone = kTone;
    tracks.titles = {test::FakeSoundtracks::usable("fake")};
    auto context = f.context(unpackedRoot(), &sounds);
    context.soundtracks = &tracks;
    sounds.setCategoryVolume(SoundCategory::Effects, 0.0f); // the menu's own sounds, unheard
    TitleScene title;
    PlayerSelectScene select;
    REQUIRE(title.open(device, context));
    title.step(1, MenuInput{.start = true}); // the menu, where that music begins
    REQUIRE(title.soundtrackHeard() == "fake");
    const auto music = title.musicHandle();
    REQUIRE(select.open(device, context, -1, {}, false, music));
    title.releaseMusic();
    title.close();
    // It opened nothing of its own: the title's music heard is its music, the rest stopped.
    CHECK(tracks.opened == std::vector<std::string>{"fake"});
    CHECK(sounds.isPlaying(music));
    CHECK(select.musicPlaying());
    drain(mixer, sounds);
    CHECK(sounds.voiceCount() == 1);
    CHECK(level(mixed(mixer, sounds)) == kTone);
    CHECK(tracks.counts.at("fake")->rewinds == 0);
    select.close();
    CHECK_FALSE(sounds.isPlaying(music));
}

TEST_CASE("character selection opened on its own plays the chosen soundtrack's main menu music",
          "[select][select-music][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f("select-own-music");
    test::FakeSoundtracks tracks;
    tracks.tone = kTone;
    tracks.titles = {
        test::FakeSoundtracks::usable("fake"),
        {.id = "absent", .label = "soundtrack.absent", .installed = false, .hasTrack = true}};
    auto context = f.context(unpackedRoot(), &sounds);
    context.soundtracks = &tracks;
    PlayerSelectScene select;
    const auto opens = [&] {
        REQUIRE(select.open(device, context, -1));
        CHECK(select.musicPlaying());
        CHECK(sounds.voiceCount() == 1);
        return mixed(mixer, sounds);
    };
    SECTION("its own is Dark Legacy's, asking nothing") {
        CHECK(opens() == selectMusicAlone(context.unpackedRoot));
        CHECK(tracks.titleAsks == 0);
        CHECK(tracks.opened.empty());
        CHECK(tracks.selectionsOpened.empty());
    }
    SECTION("another's, opened alone") {
        f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
        CHECK(level(opens()) == kTone);
        CHECK(tracks.opened == std::vector<std::string>{"fake"});
    }
    SECTION("one that will not open leaves Dark Legacy's") {
        f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
        tracks.refused = "fake";
        CHECK(opens() == selectMusicAlone(context.unpackedRoot));
        CHECK(tracks.opened == std::vector<std::string>{"fake"});
    }
    SECTION("one not installed is not asked for") {
        f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "absent");
        CHECK(opens() == selectMusicAlone(context.unpackedRoot));
        CHECK(tracks.opened.empty());
    }
    SECTION("without the soundtracks, Dark Legacy's") {
        f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
        context.soundtracks = nullptr;
        CHECK(opens() == selectMusicAlone(context.unpackedRoot));
        CHECK(tracks.opened.empty());
    }
    select.close();
    CHECK_FALSE(select.musicPlaying());
}

TEST_CASE("character selection stops the title's music for a soundtrack's own selection music "
          "and plays that from its start",
          "[select][title][music-handoff][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::assetOrSkip("TITLE/textures.ngc");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f("select-own-selection-music");
    f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
    test::FakeSoundtracks tracks;
    tracks.tone = kTone;
    tracks.titles = {test::FakeSoundtracks::usable("fake")};
    tracks.ownSelection = {"fake"};
    MenuSoundtracks menu(tracks); // as the game gives both screens its soundtracks
    auto context = f.context(unpackedRoot(), &sounds);
    context.soundtracks = &menu;
    sounds.setCategoryVolume(SoundCategory::Effects, 0.0f); // the menu's own sounds, unheard
    TitleScene title;
    PlayerSelectScene select;
    REQUIRE(title.open(device, context));
    title.step(1, MenuInput{.start = true});
    REQUIRE(title.soundtrackHeard() == "fake");
    const auto music = title.musicHandle();
    REQUIRE(select.open(device, context, -1, {}, false, music));
    title.releaseMusic();
    title.close();
    CHECK_FALSE(sounds.isPlaying(music));
    CHECK(select.musicPlaying());
    CHECK(tracks.opened == std::vector<std::string>{"fake"});
    CHECK(tracks.selectionsOpened == std::vector<std::string>{"fake"});
    CHECK(tracks.selectionCounts.at("fake")->rewinds == 0);
    drain(mixer, sounds);
    CHECK(sounds.voiceCount() == 1);
    CHECK(level(mixed(mixer, sounds)) == tracks.selectionTone);
    select.close();
    CHECK_FALSE(select.musicPlaying());
}

TEST_CASE("selection music of a soundtrack's own that will not open gives way to Dark Legacy's "
          "from its start, the title's music stopped",
          "[select][music-handoff][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::assetOrSkip("TITLE/textures.ngc");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f("select-refused-selection-music");
    f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
    test::FakeSoundtracks tracks;
    tracks.tone = kTone;
    tracks.titles = {test::FakeSoundtracks::usable("fake")};
    tracks.ownSelection = {"fake"};
    tracks.refusedSelection = "fake";
    auto context = f.context(unpackedRoot(), &sounds);
    context.soundtracks = &tracks;
    sounds.setCategoryVolume(SoundCategory::Effects, 0.0f); // the menu's own sounds, unheard
    TitleScene title;
    PlayerSelectScene select;
    REQUIRE(title.open(device, context));
    title.step(1, MenuInput{.start = true});
    const auto music = title.musicHandle();
    REQUIRE(select.open(device, context, -1, {}, false, music));
    // S_SELECTMUS from its start, beside a player that started it at the same moment.
    SoundSet bank;
    REQUIRE(bank.load(context.unpackedRoot / "audio/SELECT"));
    const auto cue = bank.find("S_SELECTMUS");
    REQUIRE(cue);
    AudioMixer expectedMixer(48000);
    SoundPlayer expectedPlayer(expectedMixer);
    expectedPlayer.play(bank.sequence(*cue), 1, SoundCategory::Music);
    title.releaseMusic();
    title.close();
    CHECK_FALSE(sounds.isPlaying(music));
    CHECK(select.musicPlaying());
    // Once the title's music has faded out, only Dark Legacy's is heard.
    mixed(mixer, sounds, kSettleFrames);
    mixed(expectedMixer, expectedPlayer, kSettleFrames);
    CHECK(mixed(mixer, sounds) == mixed(expectedMixer, expectedPlayer));
    select.close();
    CHECK_FALSE(select.musicPlaying());
}

TEST_CASE("character selection opened on its own plays a soundtrack's own selection music where "
          "it has some",
          "[select][select-music][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f("select-own-selection-alone");
    f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
    test::FakeSoundtracks tracks;
    tracks.tone = kTone;
    tracks.titles = {test::FakeSoundtracks::usable("fake")};
    tracks.ownSelection = {"fake"};
    MenuSoundtracks menu(tracks);
    auto context = f.context(unpackedRoot(), &sounds);
    context.soundtracks = &menu;
    PlayerSelectScene select;
    const auto opens = [&] {
        REQUIRE(select.open(device, context, -1));
        CHECK(select.musicPlaying());
        CHECK(sounds.voiceCount() == 1);
        const auto out = mixed(mixer, sounds);
        select.close();
        mixed(mixer, sounds, kSettleFrames);
        return out;
    };
    SECTION("its own, in place of its main menu music") {
        CHECK(level(opens()) == tracks.selectionTone);
        CHECK(tracks.selectionsOpened == std::vector<std::string>{"fake"});
        CHECK(tracks.opened.empty());
    }
    SECTION("its own that will not open, asked for once, leaves Dark Legacy's") {
        tracks.refusedSelection = "fake";
        CHECK(opens() == selectMusicAlone(context.unpackedRoot));
        CHECK(opens() == selectMusicAlone(context.unpackedRoot));
        CHECK(tracks.selectionsOpened == std::vector<std::string>{"fake"});
        CHECK(tracks.opened.empty());
    }
    SECTION("its own that throws is told of once, and leaves Dark Legacy's") {
        tracks.throwingSelection = "fake";
        std::vector<f32> first;
        const auto said = test::logWhile([&] { first = opens(); });
        CHECK(said.failure == nullptr);
        CHECK(std::ranges::count_if(said.warnings, [](const std::string& warning) {
                  return warning.contains("fake character selection music");
              }) == 1);
        CHECK(first == selectMusicAlone(context.unpackedRoot));
        const auto again = test::logWhile([&] { first = opens(); });
        CHECK(again.warnings.empty());
        CHECK(first == selectMusicAlone(context.unpackedRoot));
    }
    SECTION("none of its own: its main menu music") {
        tracks.ownSelection.clear();
        CHECK(level(opens()) == kTone);
        CHECK(tracks.selectionsOpened == std::vector<std::string>{"fake"});
        CHECK(tracks.opened == std::vector<std::string>{"fake"});
    }
}

TEST_CASE("main menu music the title found would not open is not asked for again by character "
          "selection",
          "[select][select-music][assets]") {
    test::assetOrSkip("audio/SELECT.vbk");
    test::assetOrSkip("TITLE/textures.ngc");
    test::FakeRenderDevice device;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    Fixture f("select-refused-music");
    f.config.audio.soundtracks.insert_or_assign(std::string(kDarkLegacySoundtrack), "fake");
    test::FakeSoundtracks tracks;
    tracks.titles = {test::FakeSoundtracks::usable("fake")};
    tracks.refused = "fake";
    MenuSoundtracks menu(tracks); // as the game gives both screens its soundtracks
    auto context = f.context(unpackedRoot(), &sounds);
    context.soundtracks = &menu;
    TitleScene title;
    REQUIRE(title.open(device, context));
    CHECK(title.soundtrackHeard() == kDarkLegacySoundtrack);
    title.close();
    mixed(mixer, sounds, kSettleFrames);
    REQUIRE(sounds.voiceCount() == 0);
    // Each opening on its own, as from the tower, plays Dark Legacy's without asking again.
    PlayerSelectScene select;
    for (s32 opening = 0; opening < 2; ++opening) {
        CAPTURE(opening);
        REQUIRE(select.open(device, context, -1));
        CHECK(select.musicPlaying());
        CHECK(sounds.voiceCount() == 1);
        CHECK(mixed(mixer, sounds) == selectMusicAlone(context.unpackedRoot));
        select.close();
        mixed(mixer, sounds, kSettleFrames);
    }
    CHECK(tracks.opened == std::vector<std::string>{"fake"});
}

TEST_CASE("the starting player joins and others join on Start", "[game][select][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-join");
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 2));
    REQUIRE(scene.lane(2).active());
    REQUIRE_FALSE(scene.lane(0).active());
    REQUIRE(scene.step(1, nobody()) == SelectOutcome::Running);
    REQUIRE(scene.step(1, player(0, false, false, true)) == SelectOutcome::Running);
    REQUIRE(scene.lane(0).active());
    REQUIRE(scene.lane(0).state() == SelectLane::State::TopMenu);
    Input keyboard;
    keyboard.addTypedChar('a');
    REQUIRE(scene.readInputs(keyboard)[0].typed.empty());
    REQUIRE(scene.step(1, player(0, true)) == SelectOutcome::Running); // New
    REQUIRE(scene.lane(0).state() == SelectLane::State::NameEntry);
    REQUIRE(scene.readInputs(keyboard)[0].typed == "a");
    REQUIRE(scene.readInputs(keyboard)[2].typed.empty());

    const Mat4 projection = makeLetterboxProjection(640, 448, 1920, 1080);
    scene.render(device, projection, 640.0f, 448.0f);
    REQUIRE(device.draws.size() >= 8);
    const auto& margins = device.draws.back();
    CHECK(margins.transform == Mat4{1});
    CHECK(test::minCorner(margins) == Vec2{-1, -1});
    CHECK(test::maxCorner(margins) == Vec2{1, 1});
    CHECK(margins.vertices.front().color == Color::black());
    CHECK_FALSE(margins.state.depthTest);
    scene.close();
    REQUIRE_FALSE(scene.isOpen());
}

TEST_CASE("Manage Character opens its player's save menu with the rest of the party retained",
          "[game][select][pause][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-manage");
    CharacterSave first;
    first.name = "FIRST";
    first.gold = 123;
    CharacterSave second;
    second.name = "SECOND";
    second.gold = 456;
    const std::array party{PartyMember{1, first, 0}, PartyMember{3, second, 2}};
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 3, party, true));
    REQUIRE(scene.lane(1).lockedIn());
    REQUIRE(scene.lane(1).save().toJson() == first.toJson());
    REQUIRE(scene.lane(1).slotInUse() == 0);
    REQUIRE(scene.lane(3).state() == SelectLane::State::SaveMenu);
    REQUIRE(scene.lane(3).save().toJson() == second.toJson());
    REQUIRE(scene.lane(3).slotInUse() == 2);
    REQUIRE_FALSE(scene.lane(0).active());
    REQUIRE(scene.step(1, nobody()) == SelectOutcome::Running);
    scene.close();
}

TEST_CASE("backing out of the last lane cancels the screen", "[game][select][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-cancel");
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    REQUIRE(scene.step(1, player(0, false, true)) == SelectOutcome::Cancelled);
}

TEST_CASE("Manage Character Game Over removes only that player from the returned party",
          "[game][select][manage-game-over][assets]") {
    const bool saved = GENERATE(false, true);
    const bool withTeammate = GENERATE(false, true);
    CAPTURE(saved, withTeammate);
    test::FakeRenderDevice device;
    const Fixture f("select-scene-game-over");
    CharacterSave leaving;
    leaving.name = "LEAVING";
    const auto slot = saved ? std::optional<usize>{0} : std::nullopt;
    std::vector party{PartyMember{0, leaving, slot}};
    CharacterSave staying;
    staying.name = "STAYING";
    staying.gold = 456;
    if (withTeammate) {
        party.push_back(PartyMember{2, staying});
    }
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0, party, true));
    REQUIRE(scene.lane(0).state() == SelectLane::State::SaveMenu);
    auto up = nobody();
    up[0].up = true;
    scene.step(1, up); // Game Over, immediately above Done.
    auto outcome = scene.step(1, player(0, true));
    if (!saved) {
        REQUIRE(scene.lane(0).state() == SelectLane::State::QuitConfirm);
        CHECK(scene.party().size() == party.size());
        scene.step(1, up); // Yes; the default is No for an unsaved character.
        outcome = scene.step(1, player(0, true));
    }
    CHECK_FALSE(scene.lane(0).active());
    CHECK_FALSE(scene.lane(0).hasCharacter());
    if (withTeammate) {
        for (s32 frame = 0; frame < 200 && outcome == SelectOutcome::Running; ++frame) {
            outcome = scene.step(1, nobody());
        }
        CHECK(outcome == SelectOutcome::Done);
        const auto result = scene.party();
        REQUIRE(result.size() == 1);
        CHECK(result[0].player == 2);
        CHECK(result[0].save.toJson() == staying.toJson());
    } else {
        CHECK(outcome == SelectOutcome::Cancelled);
        CHECK(scene.party().empty());
    }
}

TEST_CASE("the screen finishes once every player is locked in", "[game][select][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-done");
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    scene.step(1, player(0, true)); // New
    REQUIRE(scene.lane(0).state() == SelectLane::State::NameEntry);
    scene.step(1, player(0, true)); // accept the end mark: a random name
    scene.step(NameEntry::kFlashTicks + 1, nobody());
    REQUIRE(scene.lane(0).state() == SelectLane::State::ClassPick);
    scene.step(1, player(0, false, false, false, true));
    REQUIRE(scene.lane(0).pickedClass() == 1);
    scene.step(1, player(0, true));
    REQUIRE(scene.lane(0).lockedIn());
    SelectOutcome outcome = SelectOutcome::Running;
    s32 frames = 0;
    while (outcome == SelectOutcome::Running && frames < 200) {
        outcome = scene.step(1, nobody());
        ++frames;
    }
    REQUIRE(outcome == SelectOutcome::Done);
    REQUIRE(frames > PlayerSelectScene::kIdleFrames);
}

TEST_CASE("a player joining a game in progress finds the party locked in beside them",
          "[game][select][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-join");
    const auto context = f.context();
    PlayerSelectScene scene;
    CharacterSave playing;
    playing.name = "ALREADY";
    playing.character = 1;
    const std::array party{PartyMember{1, playing, std::optional<usize>{0}}};
    REQUIRE(scene.open(device, context, 0, party));
    CHECK(scene.lane(1).lockedIn());
    CHECK(scene.lane(1).save().name == "ALREADY");
    CHECK(scene.lane(1).slotInUse() == std::optional<usize>{0});
    CHECK(scene.lane(0).state() == SelectLane::State::TopMenu);
    // The joiner thinking better of it leaves the party as it was.
    scene.step(1, player(0, false, true));
    CHECK_FALSE(scene.lane(0).active());
    SelectOutcome outcome = SelectOutcome::Running;
    for (s32 frame = 0; frame < 200 && outcome == SelectOutcome::Running; ++frame) {
        outcome = scene.step(1, nobody());
    }
    CHECK(outcome == SelectOutcome::Done);
    CHECK(scene.lane(1).lockedIn());
}

TEST_CASE("selection entry keeps every simultaneous joining Start without advancing existing lanes",
          "[game][select][multiplayer][assets]") {
    // check_active_players (0x8008FED4) collects every inactive controller before
    // init_player_select(1); the screen transition must not lose the later presses.
    test::FakeRenderDevice device;
    const Fixture f("select-simultaneous-join");
    CharacterSave existing;
    existing.name = "HERE";
    bool inTower = false;
    const auto context = f.context();
    PlayerSelectScene scene;
    SECTION("from the tower") {
        const std::array party{PartyMember{2, existing, 1, false, 0, {14}}};
        REQUIRE(scene.open(device, context, -1, party));
        inTower = true;
    }
    SECTION("from the title") {
        REQUIRE(scene.open(device, context, 2));
    }
    PlayerSelectScene::Inputs joining{};
    for (auto& input : joining) {
        input.start = true;
        input.select = true;
    }
    scene.join(joining);
    CHECK(scene.lane(0).state() == SelectLane::State::TopMenu);
    CHECK(scene.lane(1).state() == SelectLane::State::TopMenu);
    CHECK(scene.lane(3).state() == SelectLane::State::TopMenu);
    if (inTower) {
        CHECK(scene.lane(2).lockedIn());
        REQUIRE(scene.party().size() == 1);
        CHECK(scene.party()[0].slot == 1);
        CHECK(scene.party()[0].helpHeard == std::vector<s32>{14});
    } else {
        CHECK(scene.lane(2).state() == SelectLane::State::TopMenu);
        CHECK(scene.party().empty());
    }
    CHECK(scene.time() == 0);
    scene.close();
    scene.join(joining);
    CHECK_FALSE(scene.lane(0).active());
}

TEST_CASE("Sumner greets a locked-in character by costume and class", "[game][select][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-scene-greeting");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const auto context = f.context(unpackedRoot(), &sounds);
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    REQUIRE_FALSE(scene.speaking());
    const usize before = sounds.voiceCount(); // the music, when the bank is there
    scene.step(1, player(0, true));           // New
    scene.step(1, player(0, true));           // a random name
    scene.step(NameEntry::kFlashTicks + 1, nobody());
    scene.step(1, player(0, true)); // lock in the warrior
    REQUIRE(scene.lane(0).lockedIn());
    REQUIRE(scene.speaking());
    REQUIRE(sounds.voiceCount() > before); // the welcome (and the select click)

    // The name line follows the welcome, so Sumner is still speaking once the welcome alone
    // would have ended, and quiet some seconds later.
    SoundSet bank;
    REQUIRE(bank.load(unpackedRoot() / "audio" / "SELECT"));
    const SoundSequence welcome = bank.sequence(bank.find("S_WELCOME").value());
    f64 welcomeSeconds = 0.0;
    for (const SoundSequenceStep& step : welcome.steps) {
        welcomeSeconds += step.clip->seconds();
    }
    std::vector<f32> out(usize{4800} * 2); // a tenth of a second of stereo
    const auto drain = [&](f64 seconds) {
        const auto chunks = static_cast<s32>(std::ceil(seconds * 10.0));
        for (s32 i = 0; i < chunks; ++i) {
            mixer.mix(out);
            sounds.update();
        }
    };
    drain(welcomeSeconds + 0.5);
    REQUIRE(scene.speaking());
    drain(10.0);
    REQUIRE_FALSE(scene.speaking());
}

TEST_CASE("selection waits for the complete queued greetings before entering play",
          "[select][select-welcome][assets][multiplayer]") {
    // BGMusicStart (800A1144), called before round start, drains sndFxUpdate's
    // narration queue before replacing the select bank with level audio.
    test::FakeRenderDevice device;
    const Fixture f("select-welcome-completion");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const auto context = f.context(unpackedRoot(), &sounds);
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    scene.step(1, player(2, false, false, true));
    PlayerSelectScene::Inputs choose{};
    choose[0].select = choose[2].select = true;
    scene.step(1, choose); // New, in both nonadjacent lanes.
    scene.step(1, choose); // Random names.
    scene.step(NameEntry::kFlashTicks + 1, nobody());
    scene.step(1, choose);
    REQUIRE(scene.lane(0).lockedIn());
    REQUIRE(scene.lane(2).lockedIn());
    REQUIRE(scene.speaking());
    scene.step(200, nobody()); // Finish the portraits without advancing the audio device.
    SelectOutcome outcome = SelectOutcome::Running;
    for (s32 frame = 0; frame <= PlayerSelectScene::kIdleFrames; ++frame) {
        outcome = scene.step(1, nobody());
    }
    CHECK(outcome == SelectOutcome::Running);

    SoundSet bank;
    REQUIRE(bank.load(context.unpackedRoot / "audio/SELECT"));
    const auto duration = [&](std::string_view name) {
        const auto index = bank.find(name);
        REQUIRE(index);
        f64 seconds = 0;
        for (const auto& part : bank.sequence(*index).steps) {
            seconds += part.clip->seconds();
        }
        return seconds;
    };
    std::array<f64, 2> lengths{};
    for (usize i = 0; i < lengths.size(); ++i) {
        const auto& save = scene.lane(static_cast<s32>(i * 2)).save();
        lengths[i] = duration("S_WELCOME") + duration(std::format("S_{}{}1S", colorCode(save.color),
                                                                  classCode(save.character)));
    }
    std::array<f32, 9600> audio{};
    const auto drain = [&](f64 seconds) {
        const auto chunks = static_cast<s32>(std::ceil(seconds * 10));
        for (s32 chunk = 0; chunk < chunks; ++chunk) {
            mixer.mix(audio);
            sounds.update();
        }
    };
    drain(std::max(lengths[0], lengths[1]) + 0.3);
    // Simultaneous welcomes must not overlap, or the last handle ends too early.
    CHECK(scene.speaking());
    CHECK(scene.step(1, nobody()) == SelectOutcome::Running);
    drain(lengths[0] + lengths[1] + 1);
    CHECK_FALSE(scene.speaking());
    for (s32 frame = 0; frame <= PlayerSelectScene::kIdleFrames; ++frame) {
        outcome = scene.step(1, nobody());
    }
    CHECK(outcome == SelectOutcome::Done);
}

TEST_CASE("closing selection cancels its queued welcome without stopping unrelated audio",
          "[select][select-welcome][select-audio-lifetime][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-welcome-close");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const SoundClip unrelatedClip{48000, 1, std::vector<f32>(480, 0.01f)};
    SoundSequence unrelatedSequence;
    unrelatedSequence.steps.push_back({&unrelatedClip, true, true});
    const auto unrelated = sounds.play(unrelatedSequence);
    const auto context = f.context(unpackedRoot(), &sounds);
    std::array<f32, 960> audio{};
    const auto audioStep = [&] {
        mixer.mix(audio);
        sounds.update();
    };
    {
        PlayerSelectScene scene;
        REQUIRE(scene.open(device, context, 0));
        scene.step(1, player(0, true));
        scene.step(1, player(0, true));
        scene.step(NameEntry::kFlashTicks + 1, nobody());
        scene.step(1, player(0, true));
        REQUIRE(scene.speaking());
        scene.close();
        // Stop here on the unfixed implementation, before feeding any stale borrowers.
        REQUIRE_FALSE(scene.speaking());
        audioStep();
        CHECK(sounds.voiceCount() == 1);
        CHECK(sounds.isPlaying(unrelated));
        REQUIRE(scene.open(device, context, 0));
        scene.step(1, player(0, true)); // A live menu cue and music when destroyed.
    }
    audioStep();
    CHECK(sounds.voiceCount() == 1);
    for (s32 step = 0; step < 200; ++step) {
        audioStep();
    }
    CHECK(sounds.isPlaying(unrelated));
    CHECK(sounds.voiceCount() == 1);
    CHECK(std::ranges::all_of(audio, [](f32 value) { return value == 0.01f; }));
}

TEST_CASE("a missing class announcement finishes after the welcome without holding selection",
          "[select][select-welcome][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-welcome-no-name");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const auto context = f.context(unpackedRoot(), &sounds);
    SoundSet bank;
    REQUIRE(bank.load(context.unpackedRoot / "audio/SELECT"));
    REQUIRE_FALSE(bank.find("S_REDSUM1S"));
    CharacterSave save;
    save.name = "SUMNER";
    save.character = kSumnerClass;
    save.classUnlock = 0xFFFF;
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    REQUIRE(slots.write(0, save));
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 0));
    scene.step(1, player(0, true)); // Load, initially highlighted when a save exists.
    scene.step(1, player(0, true));
    scene.step(SelectLane::kOperationStepTicks * 3, nobody());
    scene.step(SelectLane::kNoticeTicks, nobody());
    REQUIRE(scene.lane(0).pickedClass() == kSumnerClass);
    scene.step(1, player(0, true));
    REQUIRE(scene.lane(0).state() == SelectLane::State::SaveMenu);
    scene.step(1, player(0, true)); // Loaded characters confirm Done after choosing their class.
    REQUIRE(scene.lane(0).lockedIn());
    REQUIRE(scene.speaking());
    scene.step(200, nobody());
    CHECK(scene.step(1, nobody()) == SelectOutcome::Running);
    std::array<f32, 9600> audio{};
    for (s32 chunk = 0; chunk < 100; ++chunk) {
        mixer.mix(audio);
        sounds.update();
    }
    REQUIRE_FALSE(scene.speaking());
    SelectOutcome outcome = SelectOutcome::Running;
    for (s32 frame = 0; frame <= PlayerSelectScene::kIdleFrames; ++frame) {
        outcome = scene.step(1, nobody());
    }
    CHECK(outcome == SelectOutcome::Done);
}

TEST_CASE("the native character preview panel follows highlighted costume colors",
          "[select][select-banner][assets]") {
    // setup_player_display uses player_rgb on S4_<class>; the border and
    // BK_RUNE_STONE_02 strip are separate artwork, not additional tint recipients.
    test::FakeRenderDevice device;
    const Fixture f("select-banner");
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.open(device, context, 2));
    scene.step(1, player(2, true));
    scene.step(1, player(2, true));
    scene.step(NameEntry::kFlashTicks + 1, nobody());
    REQUIRE(scene.lane(2).state() == SelectLane::State::ClassPick);
    TextureSet reference;
    REQUIRE(reference.load(context.unpackedRoot / "SELECT"));
    const auto projection = makeScreenProjection(640, 448);
    for (s32 character = 0; character < kStartingClassCount; ++character) {
        REQUIRE(scene.lane(2).pickedClass() == character);
        const auto panel = reference.find(std::format("S4_{}", classCode(character)));
        REQUIRE(panel);
        for (s32 color = 0; color < kColorCount; ++color) {
            const auto picked = scene.lane(2).pickedColor();
            CAPTURE(character, picked);
            device.draws.clear();
            scene.render(device, projection, 640, 448);
            const auto found = std::ranges::find_if(device.draws, [&](const auto& draw) {
                const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
                return texture != nullptr && texture->pixels == reference.image(*panel).pixels &&
                       test::minCorner(draw) == Vec2{256, 320} &&
                       test::maxCorner(draw) == Vec2{384, 384};
            });
            REQUIRE(found != device.draws.end());
            CHECK(std::ranges::all_of(found->vertices, [&](const auto& vertex) {
                return vertex.color == boxTint(picked, true);
            }));
            PlayerSelectScene::Inputs up{};
            up[2].up = true;
            scene.step(1, up);
        }
        scene.step(1, player(2, false, false, false, true));
    }
}

TEST_CASE("post-shop prompts surviving lanes and retains fallen character checkpoints",
          "[game][select][post-shop][assets][multiplayer]") {
    test::FakeRenderDevice device;
    const Fixture f("select-after-shop");
    CharacterSave alive;
    alive.name = "ALIVE";
    alive.gold = 4321;
    CharacterSave fallen;
    fallen.name = "FALLEN";
    const std::array party{PartyMember{0, alive, std::nullopt, false, 0, {14, 27}},
                           PartyMember{2, alive, 1}, PartyMember{3, fallen, 2, true}};
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    REQUIRE(slots.write(2, fallen));
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.openAfterLevel(device, context, party));
    CHECK(scene.lane(0).state() == SelectLane::State::SaveMenu);
    CHECK(scene.lane(2).state() == SelectLane::State::SaveMenu);
    CHECK(scene.lane(3).lockedIn());
    CHECK_FALSE(scene.lane(1).active());
    scene.step(1, player(3, true, true, true, true));
    CHECK(scene.lane(3).lockedIn());
    CHECK(scene.step(60, player(0, false, true)) == SelectOutcome::Running);
    CHECK(scene.lane(0).state() == SelectLane::State::SaveMenu);
    scene.step(1, player(0, true)); // Done; the other survivor still owns its menu.
    CHECK(scene.lane(0).lockedIn());
    auto restart = player(0, false, false, true);
    restart[3].start = true;
    scene.step(1, restart);
    CHECK(scene.lane(0).state() == SelectLane::State::SaveMenu);
    CHECK(scene.lane(3).lockedIn());
    CHECK(scene.step(60, nobody()) == SelectOutcome::Running);
    scene.step(1, player(0, true));
    scene.step(1, player(2, true));
    SelectOutcome outcome = SelectOutcome::Running;
    for (s32 i = 0; i <= PlayerSelectScene::kIdleFrames; ++i) {
        outcome = scene.step(1, nobody());
    }
    CHECK(outcome == SelectOutcome::Done);
    const auto result = scene.party();
    REQUIRE(result.size() == 3);
    CHECK(result[0].save.toJson() == alive.toJson());
    CHECK(result[0].helpHeard == std::vector<s32>{14, 27});
    CHECK(result[1].slot == 1);
    CHECK(result[2].fallen);
    CHECK(result[2].slot == 2);
    CHECK(result[2].save.toJson() == fallen.toJson());
    const auto checkpoint = scene.saves().load(2);
    REQUIRE(checkpoint.has_value());
    CHECK(checkpoint->toJson() == fallen.toJson());
}

TEST_CASE("post-shop cancels when only fallen checkpoints remain without discarding them",
          "[game][select][post-shop][fallen-only][assets][multiplayer]") {
    test::FakeRenderDevice device;
    const Fixture f("select-after-shop-fallen-only");
    CharacterSave survivor;
    survivor.name = "LEAVE";
    survivor.gold = 4321;
    CharacterSave fallen;
    fallen.name = "FALLEN";
    fallen.gold = 123;
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    REQUIRE(slots.write(1, survivor));
    REQUIRE(slots.write(2, fallen));
    const std::array party{PartyMember{0, survivor, 1},
                           PartyMember{3, fallen, 2, true, 0, {14, 27}}};
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.openAfterLevel(device, context, party));
    REQUIRE(scene.lane(0).state() == SelectLane::State::SaveMenu);
    REQUIRE(scene.lane(3).lockedIn());
    PlayerSelectScene::Inputs up{};
    up[0].up = true; // Done -> Quit.
    REQUIRE(scene.step(1, up) == SelectOutcome::Running);

    SECTION("the last survivor quits") {
        CHECK(scene.step(1, player(0, true)) == SelectOutcome::Cancelled);
        for (s32 tick = 0; tick <= PlayerSelectScene::kIdleFrames; ++tick) {
            CHECK(scene.step(1, nobody()) == SelectOutcome::Cancelled);
        }
    }
    SECTION("another player is still choosing a replacement") {
        auto inputs = player(0, true);
        inputs[2].start = true;
        CHECK(scene.step(1, inputs) == SelectOutcome::Running);
        REQUIRE(scene.lane(2).active());
        REQUIRE_FALSE(scene.lane(2).hasCharacter());
        for (s32 tick = 0; tick <= PlayerSelectScene::kIdleFrames; ++tick) {
            CHECK(scene.step(1, nobody()) == SelectOutcome::Running);
        }
    }

    REQUIRE_FALSE(scene.lane(0).active());
    const auto remaining = scene.party();
    REQUIRE(remaining.size() == 1);
    CHECK(remaining[0].player == 3);
    CHECK(remaining[0].fallen);
    CHECK(remaining[0].slot == 2);
    CHECK(remaining[0].helpHeard == std::vector<s32>{14, 27});
    CHECK(remaining[0].save.toJson() == fallen.toJson());
    const auto savedFallen = slots.load(2);
    REQUIRE(savedFallen);
    CHECK(savedFallen->toJson() == fallen.toJson());
    const auto savedSurvivor = slots.load(1);
    REQUIRE(savedSurvivor);
    CHECK(savedSurvivor->toJson() == survivor.toJson());
}

TEST_CASE("post-shop lanes cannot race for another lane's pending save slot",
          "[game][select][post-shop][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-after-shop-reservations");
    CharacterSave first;
    first.name = "FIRST";
    CharacterSave second;
    second.name = "SECOND";
    const std::array party{PartyMember{0, first, std::nullopt, false, 0, {14}},
                           PartyMember{1, second}};
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.openAfterLevel(device, context, party));
    PlayerSelectScene::Inputs both{};
    both[0].up = both[1].up = true;
    for (s32 i = 0; i < 3; ++i) {
        scene.step(1, both); // Done -> Quit -> Change -> Save; no files to load.
    }
    both = {};
    both[0].select = both[1].select = true;
    scene.step(1, both);
    REQUIRE(scene.lane(0).state() == SelectLane::State::SavePick);
    REQUIRE(scene.lane(1).state() == SelectLane::State::SavePick);
    scene.step(1, both);
    CHECK(scene.lane(0).state() == SelectLane::State::Saving);
    CHECK(scene.lane(1).state() == SelectLane::State::SavePick);
    CHECK(scene.lane(0).reservedSlot() == 0);
    scene.step(SelectLane::kOperationStepTicks * 3, nobody());
    const auto saved = scene.saves().load(0);
    REQUIRE(saved.has_value());
    CHECK(saved->name == "FIRST");
    CHECK(scene.party()[0].slot == 0);
    CHECK(scene.party()[0].helpHeard == std::vector<s32>{14});
    CHECK_FALSE(scene.party()[1].slot.has_value());
    scene.step(1, player(1, true));
    CHECK(scene.lane(1).state() == SelectLane::State::SavePick);
}

TEST_CASE("post-shop keeps Done selected and protects an existing save when overwrite is refused",
          "[game][select][post-shop][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-after-shop-focus");
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    CharacterSave save;
    save.name = "EXIST";
    REQUIRE(slots.write(0, save));
    save.gold = 4567;
    const std::array party{PartyMember{0, save, 0}};
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.openAfterLevel(device, context, party));
    // The GameCube card-directory probe returns at most one, selecting Done.
    PlayerSelectScene::Inputs up{};
    up[0].up = true;
    for (s32 i = 0; i < 4; ++i) {
        scene.step(1, up);
    }
    scene.step(1, player(0, true));
    REQUIRE(scene.lane(0).state() == SelectLane::State::SavePick);
    scene.step(1, player(0, true));
    REQUIRE(scene.lane(0).state() == SelectLane::State::OverwriteConfirm);
    scene.step(1, player(0, true)); // No is the default; leave the old file alone.
    const auto before = slots.load(0);
    REQUIRE(before.has_value());
    CHECK(before->gold != save.gold);
    CHECK(scene.party()[0].save.gold == save.gold);
}

TEST_CASE("post-shop snapshots follow a loaded character rather than the pending journey",
          "[game][select][post-shop][assets]") {
    test::FakeRenderDevice device;
    const Fixture f("select-after-shop-load");
    SaveSlots slots;
    REQUIRE(slots.open(f.config.saveDirectory(), f.config.save.slots));
    CharacterSave saved;
    saved.name = "SAME";
    saved.gold = 250;
    REQUIRE(slots.write(0, saved));
    CharacterSave live = saved;
    live.gold = 600;
    const std::array party{PartyMember{0, live, 0, false, 0, {14}}};
    const auto context = f.context();
    PlayerSelectScene scene;
    REQUIRE(scene.openAfterLevel(device, context, party));
    PlayerSelectScene::Inputs up{};
    up[0].up = true;
    scene.step(1, up); // Quit
    scene.step(1, up); // Load
    scene.step(1, player(0, true));
    REQUIRE(scene.lane(0).state() == SelectLane::State::LoadPick);
    scene.step(1, player(0, true));
    REQUIRE(scene.lane(0).state() == SelectLane::State::Loading);
    CHECK(scene.party()[0].save.gold == 600); // No speculative replacement.
    scene.step(SelectLane::kOperationStepTicks * 3, nobody());
    REQUIRE(scene.party().size() == 1);
    CHECK(scene.party()[0].save.gold == 250);
    CHECK(scene.party()[0].helpHeard.empty()); // Loading resets even an identical name/class.
    scene.step(SelectLane::kNoticeTicks, nobody());
    REQUIRE(scene.lane(0).state() == SelectLane::State::ClassPick);
    scene.step(1, player(0, false, false, false, true));
    CHECK(scene.lane(0).pickedClass() == 1);
    CHECK(scene.party()[0].save.character == 0); // Browsing has not committed the choice.
}

} // namespace
