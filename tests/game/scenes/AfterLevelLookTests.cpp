#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/assets/TextureSet.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "FakeShopStyles.h"
#include "MenuPresses.h"
#include "TestSupport.h"
#include "game/characters/Progression.h"
#include "game/netplay/ShopSync.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/widgets/MenuInput.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct Fixture {
    test::FakeRenderDevice device;
    StringTable strings;
    GameConfig config;
    GameServices context;
    test::FakeShopStyles styles{device.idleWaits};
    std::array<PartyMember, 2> party;
    std::array<LevelResults, 2> results{{{0, {800, 65, 2400}}, {2, {120, 9, 300}}}};
    std::filesystem::path root;

    Fixture() {
        root = test::assetOrSkip("SHPDATA/SHOP.WAD").parent_path().parent_path();
        test::assetOrSkip("SELECT/textures.ngc");
        test::assetOrSkip("INVENTORY/textures.ngc");
        test::assetOrSkip("PDATA/WAR.WAD");
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        context.unpackedRoot = root;
        context.strings = &strings;
        context.config = &config;
        context.shopStyles = &styles;
        styles.offered = {{.id = "gone", .label = "shop.style.gone", .usable = false},
                          {.id = "fake", .label = "shop.style.fake", .usable = true}};
        CharacterSave first;
        first.name = "LOOKA";
        first.gold = 5000;
        CharacterSave third;
        third.name = "LOOKB";
        third.character = 1;
        party = {{{0, first}, {2, third}}};
    }

    bool open(AfterLevelScene& scene) {
        return scene.open(device, context, party, results, {1000, 100, 1000}, "G1");
    }
    void render(AfterLevelScene& scene) {
        device.draws.clear();
        scene.render(device, Mat4{1}, 512, 384);
    }
    /** Whether the frame last drawn shows Dark Legacy's own lane border. */
    bool drewDarkLegacy() {
        TextureSet art;
        REQUIRE(art.load(root / "SELECT"));
        const auto border = art.find("S1_BORDER");
        REQUIRE(border);
        const auto& pixels = art.image(*border).pixels;
        return std::ranges::any_of(device.draws, [&](const test::RecordedDraw& draw) {
            const auto* image = dynamic_cast<const test::FakeTexture*>(draw.texture);
            return image != nullptr && image->pixels == pixels;
        });
    }
    bool drewMarker() const {
        return std::ranges::any_of(device.draws, [](const test::RecordedDraw& draw) {
            return !draw.vertices.empty() &&
                   draw.vertices.front().color == test::FakeShopLook::kMarker;
        });
    }
};

TEST_CASE("the results and shop are Dark Legacy's own until another look is chosen and offered",
          "[shop][shop-look][assets]") {
    Fixture f;
    AfterLevelScene scene;
    // Dark Legacy's id asks the catalog for nothing.
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.asks == 0);
    f.render(scene);
    CHECK(f.drewDarkLegacy());
    CHECK_FALSE(f.drewMarker());
    scene.close();

    // An id no expansion offers is kept in the settings and drawn as Dark Legacy's. The catalog,
    // which builds its list afresh at each ask, is asked once.
    f.config.display.shopStyle = "future";
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.opened.empty());
    CHECK(f.styles.asks == 1);
    scene.close();

    // So is one offered but not usable on this installation.
    f.config.display.shopStyle = "gone";
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.opened.empty());
    scene.close();

    // A look offered that does not open leaves Dark Legacy's; the opener has said why.
    f.config.display.shopStyle = "fake";
    f.styles.failing = true;
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
    CHECK(f.styles.opened == std::vector<std::string>{"fake"});
    f.render(scene);
    CHECK(f.drewDarkLegacy());
    scene.close();

    // Final Stats and the campaign's last results are Dark Legacy's whatever is chosen.
    f.styles.failing = false;
    f.styles.opened.clear();
    for (const ShopVisit visit : {ShopVisit::FinalStats, ShopVisit::Completion}) {
        REQUIRE(
            scene.open(f.device, f.context, f.party, f.results, {1000, 100, 1000}, "H4", visit));
        CHECK(scene.lookId().empty());
        CHECK(f.styles.opened.empty());
        scene.close();
    }

    // Without a catalog the setting is never read into a look.
    f.context.shopStyles = nullptr;
    REQUIRE(f.open(scene));
    CHECK(scene.lookId().empty());
}

TEST_CASE("a chosen look draws the whole screen from the game's own session",
          "[shop][shop-look][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    CHECK(scene.lookId() == "fake");
    CHECK(f.styles.partySize == 2);
    f.render(scene);
    CHECK(f.drewMarker());
    CHECK_FALSE(f.drewDarkLegacy());
    CHECK(f.styles.record.draws == 1);
    CHECK(f.styles.record.borrowed); // Dark Legacy's art is lent by name
    CHECK(f.styles.record.phasesSeen == std::vector<s32>{static_cast<s32>(ShopPhase::Tally)});

    // The session runs as it does under Dark Legacy's look: the same phases at the same steps.
    AfterLevelScene plain;
    GameServices plainContext = f.context;
    plainContext.shopStyles = nullptr;
    REQUIRE(plain.open(f.device, plainContext, f.party, f.results, {1000, 100, 1000}, "G1"));
    ShopSession::Inputs select;
    select[0].select = true;
    select[2].select = true;
    for (const f64 seconds : {0.5, 9.5, 0.0, 1.0}) {
        const ShopSession::Inputs inputs = seconds == 0.0 ? select : ShopSession::Inputs{};
        CHECK(scene.update(seconds, inputs) == plain.update(seconds, inputs));
        for (usize lane = 0; lane < 2; ++lane) {
            CHECK(scene.session().lanes()[lane].phase == plain.session().lanes()[lane].phase);
            CHECK(scene.session().lanes()[lane].cursor == plain.session().lanes()[lane].cursor);
        }
    }
    f.render(scene);
    CHECK(f.styles.record.secondsSeen.back() == 11.0);
    CHECK(scene.session().lanes()[0].phase == ShopPhase::Shopping);

    // Closing waits for the device before the look's art goes.
    const u32 waits = f.device.idleWaits;
    scene.close();
    CHECK(f.styles.record.looksLetGo == 1);
    CHECK(f.styles.record.idleWaitsAtLetGo == waits + 1);
    plain.close();
}

TEST_CASE("a chosen look is handed the cues given since it last drew, once",
          "[shop][shop-look][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    REQUIRE_FALSE(scene.update(10, {}));
    ShopSession::Inputs select;
    select[0].select = true;
    scene.update(0, select);
    REQUIRE(scene.session().lanes()[0].phase == ShopPhase::Shopping);
    f.render(scene);
    ShopSession::Inputs down;
    down[0].down = true;
    scene.update(0, down);
    scene.update(1.0, {});
    scene.update(0, down);
    f.render(scene);
    f.render(scene);
    const auto& seen = f.styles.record.eventsSeen;
    REQUIRE(seen.size() == 3);
    // Both presses' cues, oldest first, in the frame after them, and in no other.
    CHECK(seen[1] == std::vector<ShopEvent>{{0, ShopCue::CursorNext}, {0, ShopCue::CursorNext}});
    CHECK(seen[2].empty());
}

TEST_CASE("the mouse presses what the chosen look lays out, in the look's own lanes",
          "[shop][shop-look][mouse][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    REQUIRE_FALSE(scene.update(10, {})); // the piles settle, Continue is offered
    f.render(scene);
    // The third seat's lane is the look's third column, x 200 to 300; its control stands at
    // the column's left top. A press there continues that lane and no other.
    ShopSession::Inputs inputs;
    inputs[2].pointer =
        Vec2{200 + test::FakeShopLook::kContinue.x + 5, test::FakeShopLook::kContinue.y + 5};
    inputs[2].pointerPressed = true;
    scene.update(0, inputs);
    CHECK(scene.session().lanes()[1].phase != ShopPhase::Tally);
    CHECK(scene.session().lanes()[0].phase == ShopPhase::Tally);
}

TEST_CASE("a look that throws is let go and Dark Legacy's draws that frame and after",
          "[shop][shop-look][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.throwsOnDraw = 2;
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    f.render(scene);
    CHECK(f.drewMarker());
    CHECK_FALSE(f.drewDarkLegacy());

    f.render(scene); // it throws: the frame is Dark Legacy's, whole
    CHECK(f.drewDarkLegacy());
    CHECK(scene.lookId().empty());
    CHECK(f.styles.record.looksLetGo == 0); // kept until the frame it threw in is drawn

    const u32 waits = f.device.idleWaits;
    scene.update(0.1, {});
    CHECK(f.styles.record.looksLetGo == 1);
    CHECK(f.styles.record.idleWaitsAtLetGo == waits + 1);
    f.render(scene);
    CHECK(f.drewDarkLegacy());
    CHECK_FALSE(f.drewMarker());
    CHECK(f.styles.record.draws == 2);
    CHECK(f.styles.opened.size() == 1); // never asked for again on this screen
}

/** The fixture's party with its first seat gaining a level, so the level panel is announced. */
void gainLevel(Fixture& f) {
    f.party[0].save.progress().experience = levelExperience(2);
    f.results[0].totals[2] = levelExperience(2);
}

/** What a screen was heard to do from its tally to its end, the same presses each time. */
struct HeardRun {
    std::vector<std::vector<std::string>> sounds; ///< the names asked for at each update
    std::vector<std::string> banks;               ///< the banks of what was played, in turn
    s32 finishedOn = -1;                          ///< the update it ended on
};

HeardRun runHeard(Fixture& f, GameServices context) {
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    context.sounds = &output;
    HeardRun run;
    const SoundPlayer::Capture capture(&output, [&](const SoundPlayer::Event& event) {
        if (event.kind == SoundPlayer::Event::Kind::Play) {
            run.banks.push_back(event.bank);
        }
    });
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, context, f.party, f.results, {1000, 100, 1000}, "G1"));
    ShopSession::Inputs accept;
    accept[0].select = true;
    accept[2].select = true;
    const auto leaving = [&] {
        return std::ranges::all_of(scene.session().lanes(), [](const ShopLane& lane) {
            return lane.phase == ShopPhase::Done ||
                   lane.inventory.phase() == InventoryPanel::Phase::Leaving;
        });
    };
    s32 step = 0;
    const auto update = [&](f64 seconds, const ShopSession::Inputs& inputs) {
        const bool finished = scene.update(seconds, inputs);
        run.sounds.push_back(scene.lastSounds());
        output.update();
        if (finished && run.finishedOn < 0) {
            run.finishedOn = step;
        }
        ++step;
    };
    update(0.1, {}); // the piles start to grow
    update(10, {});
    for (s32 press = 0; press < 40 && !leaving(); ++press) {
        update(0, accept);
    }
    for (s32 tick = 0; tick < 60 * 60 && run.finishedOn < 0; ++tick) {
        update(1.0 / 60, {});
    }
    scene.close();
    return run;
}

TEST_CASE("a look's own game is heard in place of Dark Legacy's, timed as Dark Legacy's",
          "[shop][shop-look][shop-look-sounds][audio][speech-timing][assets]") {
    Fixture f;
    test::assetOrSkip("AUDIO/COMMON.VBK");
    gainLevel(f);
    GameServices plainContext = f.context;
    plainContext.shopStyles = nullptr;
    const HeardRun plain = runHeard(f, plainContext);
    REQUIRE(plain.finishedOn > 0);
    REQUIRE(std::ranges::any_of(plain.sounds, [](const std::vector<std::string>& names) {
        return std::ranges::find(names, "S_GAINEDLEVEL") != names.end();
    }));
    REQUIRE(std::ranges::count(plain.banks, test::FakeShopSoundsRecord::kBank) == 0);

    f.config.display.shopStyle = "fake";
    f.styles.withSounds = true;
    SECTION("its own sounds, and none of Dark Legacy's") {
        const HeardRun own = runHeard(f, f.context);
        CHECK(own.finishedOn == plain.finishedOn);
        CHECK(own.sounds == plain.sounds); // still named by Dark Legacy's clips
        CHECK_FALSE(own.banks.empty());
        CHECK(std::ranges::all_of(own.banks, [](const std::string& bank) {
            return bank == test::FakeShopSoundsRecord::kBank;
        }));
        CHECK(f.styles.sounds.musicAsks == 1);
        CHECK(f.styles.sounds.tallyAsks > 0);
        CHECK(f.styles.sounds.linesAfter.size() == 1);
        CHECK_FALSE(f.styles.sounds.cues.empty());
        CHECK(std::ranges::none_of(f.styles.sounds.cues, [](const ShopEvent& event) {
            return event.cue == ShopCue::LevelGained;
        }));
    }
    SECTION("silence, timed the same") {
        f.styles.answers = {.music = test::FakeSoundAnswer::Silence,
                            .cues = test::FakeSoundAnswer::Silence,
                            .lines = test::FakeSoundAnswer::Silence,
                            .tally = test::FakeSoundAnswer::Silence};
        const HeardRun silent = runHeard(f, f.context);
        CHECK(silent.finishedOn == plain.finishedOn);
        CHECK(silent.sounds == plain.sounds);
        // Only the fake's loop of its own; the shared tally loop is not asked for again.
        CHECK(silent.banks ==
              std::vector<std::string>{std::string(test::FakeShopSoundsRecord::kBank)});
        CHECK(f.styles.sounds.tallyAsks == 1);
    }
    SECTION("Dark Legacy's own where it has none") {
        f.styles.answers = {.music = test::FakeSoundAnswer::DarkLegacy,
                            .cues = test::FakeSoundAnswer::DarkLegacy,
                            .lines = test::FakeSoundAnswer::DarkLegacy,
                            .tally = test::FakeSoundAnswer::DarkLegacy};
        HeardRun fallen = runHeard(f, f.context);
        CHECK(fallen.finishedOn == plain.finishedOn);
        CHECK(fallen.sounds == plain.sounds);
        std::erase(fallen.banks, std::string(test::FakeShopSoundsRecord::kBank));
        CHECK(fallen.banks == plain.banks);
    }
}

TEST_CASE("the screen stops every sound a look's game gave it before that game is stopped and "
          "freed",
          "[shop][shop-look][shop-look-sounds][audio][assets]") {
    Fixture f;
    gainLevel(f);
    f.config.display.shopStyle = "fake";
    f.styles.withSounds = true;
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    f.context.sounds = &output;
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    scene.update(0.1, {}); // the tally loop starts
    ShopSession::Inputs accept;
    accept[0].select = true;
    scene.update(10, {});
    scene.update(0, accept); // the level is announced
    const auto& record = f.styles.sounds;
    REQUIRE(record.given.size() >= 3); // music, tally loop and the line at least
    REQUIRE(record.kept != kNoSound);
    REQUIRE(output.isPlaying(record.given.front()));
    REQUIRE(output.isPlaying(record.kept));
    scene.close();
    CHECK(record.stops == 1);
    CHECK(record.givenPlayingAtStop == 0);
    CHECK(record.freed == 1);
    CHECK(record.playingAtFree == 0);
    CHECK_FALSE(scene.keepsWorldMusic());
}

TEST_CASE("a level line a look's game leaves silent keeps the next waiting on the one before",
          "[shop][shop-look][shop-look-sounds][audio][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.withSounds = true;
    f.styles.answers = {.music = test::FakeSoundAnswer::Silence,
                        .cues = test::FakeSoundAnswer::Silence,
                        .lines = test::FakeSoundAnswer::Own,
                        .tally = test::FakeSoundAnswer::Silence,
                        .eachLine = {test::FakeSoundAnswer::Own, test::FakeSoundAnswer::Silence}};
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    f.context.sounds = &output;
    // Three players reach their level panels together: the first line is the look's own, the
    // second silent.
    CharacterSave second = f.party[0].save;
    second.name = "LOOKC";
    std::array<PartyMember, 3> gaining{{f.party[0], {1, second}, f.party[1]}};
    std::array<LevelResults, 3> results{{f.results[0], {1, f.results[0].totals}, f.results[1]}};
    for (usize seat = 0; seat < gaining.size(); ++seat) {
        gaining.at(seat).save.progress().experience = levelExperience(2);
        results.at(seat).totals[2] = levelExperience(2);
    }
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, gaining, results, {1000, 100, 1000}, "G1"));
    scene.update(0.1, {});
    scene.update(10, {});
    ShopSession::Inputs accept;
    for (const PartyMember& member : gaining) {
        accept.at(static_cast<usize>(member.player)).select = true;
    }
    scene.update(0, accept);
    const auto& record = f.styles.sounds;
    REQUIRE(record.linesAfter.size() == 3);
    REQUIRE(record.given.size() == 2); // the first line and the third
    REQUIRE(record.given.front() != kNoSound);
    CHECK(record.linesAfter[0] == kNoSound);
    CHECK(record.linesAfter[1] == record.given.front());
    CHECK(record.linesAfter[2] == record.given.front());
    scene.close();
}

TEST_CASE("a look's game is asked for its sounds only with audio on and the look open",
          "[shop][shop-look][shop-look-sounds][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.withSounds = true;
    AfterLevelScene scene;
    // No output: nothing is heard, so nothing is asked.
    REQUIRE(f.open(scene));
    scene.update(0.1, {});
    CHECK(f.styles.sounds.visits.empty());
    scene.close();
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    f.context.sounds = &output;
    // A look that does not open brings no sounds either.
    f.styles.failing = true;
    REQUIRE(f.open(scene));
    CHECK(f.styles.sounds.visits.empty());
    scene.close();
    // Nor do Final Stats, which are Dark Legacy's own.
    f.styles.failing = false;
    REQUIRE(scene.open(f.device, f.context, f.party, f.results, {1000, 100, 1000}, "H4",
                       ShopVisit::FinalStats));
    CHECK(f.styles.sounds.visits.empty());
    scene.close();
}

TEST_CASE("a look's game hears the world it was opened from, each update and whether cues are "
          "heard",
          "[shop][shop-look][shop-look-sounds][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.withSounds = true;
    f.styles.answers.keepsWorldMusic = true;
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    f.context.sounds = &output;
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, f.party, {}, {1000, 100, 1000}, "L1", ShopVisit::Shop,
                       false, "n64"));
    CHECK(f.styles.sounds.worldGames == std::vector<std::string>{"n64"});
    CHECK(f.styles.sounds.visits == std::vector<ShopVisit>{ShopVisit::Shop});
    CHECK(scene.keepsWorldMusic());
    ShopSession::Inputs down;
    down[0].down = true;
    scene.update(0.1, down);
    const usize cues = f.styles.sounds.cues.size();
    CHECK(cues > 0);
    // An online backlog's cues are not asked for, but every update is told.
    scene.setCuesHeard(false);
    scene.update(0.1, down);
    CHECK(f.styles.sounds.cues.size() == cues);
    CHECK(f.styles.sounds.updates == std::vector<bool>{true, false});
    scene.close();
    CHECK_FALSE(scene.keepsWorldMusic());
}

TEST_CASE("a look that throws is let go, and its game's music plays on to the screen's end",
          "[shop][shop-look][shop-look-sounds][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.withSounds = true;
    f.styles.throwsOnDraw = 1;
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    f.context.sounds = &output;
    AfterLevelScene scene;
    REQUIRE(f.open(scene));
    const SoundHandle music = f.styles.sounds.given.front();
    f.render(scene);
    scene.update(0.1, {});
    REQUIRE(f.styles.record.looksLetGo == 1);
    CHECK(output.isPlaying(music));
    CHECK(f.styles.sounds.freed == 0);
    scene.close();
    CHECK_FALSE(output.isPlaying(music));
    CHECK(f.styles.sounds.freed == 1);
}

using Device = test::MenuPresses::Device;
using Way = test::MenuPresses::Way;
using Sounds = std::vector<std::string>;

/** The row of the catalog's first item of `type`. */
usize rowOfType(const AfterLevelScene& scene, s32 type) {
    const auto& items = scene.session().catalog().items();
    const auto found = std::ranges::find(items, type, &ShopItem::type);
    REQUIRE(found != items.end());
    return static_cast<usize>(found - items.begin());
}

TEST_CASE("a look whose game trades sideways buys and sells one of the row shown, a press at a "
          "time",
          "[shop][shop-look][input][assets]") {
    // The arrows, W, A, S and D (the menus' directions by default), the D-pad or the stick.
    const Device device = GENERATE(Device::Keyboard, Device::Letters, Device::Dpad, Device::Stick);
    CAPTURE(static_cast<s32>(device));
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.sideways = true;
    CharacterSave buyer;
    buyer.name = "LOOKS";
    buyer.gold = 150; // a key, and too little for another
    const std::array<PartyMember, 1> members{{{0, buyer}}};
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, members, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    REQUIRE(scene.lookId() == "fake");
    const ShopLane& lane = scene.session().lanes()[0];
    const CharacterSave& save = lane.member.save;
    test::MenuPresses hands{device};
    const auto heard = [&](const MenuInput& input) {
        ShopSession::Inputs inputs{};
        inputs[0] = input;
        scene.update(1.0 / 60, inputs);
        return scene.lastSounds();
    };
    const auto press = [&](std::initializer_list<Way> ways) {
        return heard(hands.press(f.config, ways));
    };
    const Sounds refused{"S_NO"};
    const Sounds traded{"S_PICKUPMAGIC"};
    // The way out sells nothing and buys nothing: right is refused there and never leaves.
    CHECK(press({Way::Right}) == refused);
    CHECK(press({Way::Left}) == refused);
    CHECK(lane.phase == ShopPhase::Shopping);
    CHECK(lane.cursor == 0);
    CHECK(save.gold == 150);
    // Down moves to the key, as Dark Legacy's does; right buys one at once, there it stays.
    CHECK(press({Way::Down}) == Sounds{"S_SECRETCLOCK2"});
    const usize key = rowOfType(scene, ShopItem::kKey);
    REQUIRE(lane.cursor == key);
    CHECK(press({Way::Right}) == traded);
    CHECK(save.progress().inventory.keys == 1);
    CHECK(save.gold == 50);
    CHECK(lane.cursor == key);
    // Held, it buys no more; pressed again, the purse is short and the key stays shown.
    CHECK(heard(hands.poll(f.config, {Way::Right})).empty());
    CHECK(press({Way::Right}) == refused);
    CHECK(lane.cursor == key);
    // Left sells one, and with nothing left to sell is refused.
    CHECK(press({Way::Left}) == traded);
    CHECK(save.progress().inventory.keys == 0);
    CHECK(save.gold == 125);
    CHECK(press({Way::Left}) == refused);
    CHECK(lane.cursor == key);
    // Up moves back. Down and right together move first and buy the row reached.
    CHECK(press({Way::Up}) == Sounds{"S_SECRETCLOCK1"});
    CHECK(lane.cursor == 0);
    CHECK(press({Way::Down, Way::Right}) == Sounds{"S_SECRETCLOCK2", "S_PICKUPMAGIC"});
    CHECK(lane.cursor == key);
    CHECK(save.progress().inventory.keys == 1);
    // The select button keeps its own meaning: on the way out it leaves.
    press({Way::Up});
    REQUIRE(lane.cursor == 0);
    heard(hands.press(f.config, {}, test::MenuPresses::Button::Select));
    CHECK(lane.phase == ShopPhase::AfterStats);
}

TEST_CASE("a look that trades sideways also trades on the player's own walking right and left, "
          "but for a key or button its menus give another meaning",
          "[shop][shop-look][input][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.sideways = true;
    // Slot 0's own profile, its menus on the shipped bindings: Left and A are its menu left.
    PlayerControlConfig& player = f.config.controls[0];
    player.customized = true;
    REQUIRE(player.menu.left == std::vector<Key>{Key::Left, Key::A});
    REQUIRE(player.menu.padLeft ==
            std::vector<PadButton>{PadButton::DpadLeft, PadButton::LeftStickLeft});
    CharacterSave buyer;
    buyer.name = "LOOKW";
    buyer.gold = 5000;
    buyer.progress().inventory.addKeys(3);
    const std::array<PartyMember, 1> members{{{0, buyer}}};
    AfterLevelScene scene;
    test::MenuPresses hands{Device::Dpad}; // the keyboard and the first pad are both slot 0's
    // Puts the cursor on `row`, its sound heard.
    const auto focus = [&](usize row) {
        REQUIRE(scene.focusOnline(0, row));
        scene.update(1.0 / 60, {});
    };
    const auto open = [&] {
        REQUIRE(
            scene.open(f.device, f.context, members, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
        focus(rowOfType(scene, ShopItem::kKey));
        return scene.session().lanes()[0].cursor;
    };
    const auto press = [&](std::initializer_list<Key> keys,
                           std::initializer_list<PadButton> buttons = {}) {
        ShopSession::Inputs inputs{};
        inputs[0] = hands.pressBound(f.config, keys, buttons);
        scene.update(1.0 / 60, inputs);
        return scene.lastSounds();
    };
    const auto lane = [&]() -> const ShopLane& { return scene.session().lanes()[0]; };
    const auto keys = [&] { return lane().member.save.progress().inventory.keys; };
    const Sounds traded{"S_PICKUPMAGIC"};

    SECTION("a walking right and left of the player's own keys") {
        player.play.left = {Key::J};
        player.play.right = {Key::L};
        const usize key = open();
        CHECK(press({Key::L}) == traded);
        CHECK(keys() == 4);
        CHECK(lane().member.save.gold == 4900);
        CHECK(press({Key::J}) == traded);
        CHECK(keys() == 3);
        CHECK(lane().member.save.gold == 4975);
        CHECK(lane().cursor == key);
        // Held, it trades no more; the menus' own right still buys.
        press({Key::L});
        CHECK(keys() == 4);
        ShopSession::Inputs held{};
        held[0] = hands.pollBound(f.config, {Key::L});
        scene.update(1.0 / 60, held);
        CHECK(scene.lastSounds().empty());
        CHECK(keys() == 4);
        CHECK(press({Key::Right}) == traded);
        CHECK(keys() == 5);
        CHECK(lane().cursor == key);
    }
    SECTION("a walking right and left of the player's own buttons") {
        player.play.padLeft = {PadButton::LeftBumper};
        player.play.padRight = {PadButton::RightBumper};
        const usize key = open();
        CHECK(press({}, {PadButton::RightBumper}) == traded);
        CHECK(keys() == 4);
        CHECK(press({}, {PadButton::LeftBumper}) == traded);
        CHECK(keys() == 3);
        CHECK(lane().cursor == key);
    }
    SECTION("walking keys and buttons the menus give another meaning keep that meaning") {
        player.play.left = {Key::S};                           // the menus' down
        player.play.right = {Key::A, Key::Escape, Key::Enter}; // left, the way out, select
        player.play.padRight = {PadButton::DpadLeft, PadButton::B};
        const usize key = open();
        // S moves down and sells nothing on the row it reaches.
        CHECK(press({Key::S}) == Sounds{"S_SECRETCLOCK2"});
        CHECK(lane().cursor != key);
        CHECK(keys() == 3);
        CHECK(lane().member.save.gold == 5000);
        press({Key::Up});
        REQUIRE(lane().cursor == key);
        // A and the D-pad's left are the menus' left: each sells, and neither buys though
        // walking right is bound to it.
        CHECK(press({Key::A}) == traded);
        CHECK(keys() == 2);
        CHECK(press({}, {PadButton::DpadLeft}) == traded);
        CHECK(keys() == 1);
        CHECK(lane().cursor == key);
        // Escape and B jump to the way out, buying nothing.
        CHECK(press({Key::Escape}).empty());
        CHECK(lane().cursor == 0);
        focus(key);
        CHECK(press({}, {PadButton::B}).empty());
        CHECK(lane().cursor == 0);
        CHECK(keys() == 1);
        CHECK(lane().member.save.gold == 5150);
        // Enter is select: on the way out it leaves, not refused as a buy there is.
        press({Key::Enter});
        CHECK(lane().phase == ShopPhase::AfterStats);
    }
    SECTION("the keyboard's walking keys are not those of a slot the keyboard is not given to") {
        player.device = test::MenuPresses::kPadGuid;
        player.play.right = {Key::L};
        player.play.padRight = {PadButton::RightBumper};
        const usize key = open();
        CHECK(press({Key::L}).empty());
        CHECK(keys() == 3);
        CHECK(press({}, {PadButton::RightBumper}) == traded);
        CHECK(keys() == 4);
        CHECK(lane().cursor == key);
    }
}

TEST_CASE("walking right and left neither steer nor trade in a look that does not trade sideways",
          "[shop][shop-look][input][assets]") {
    const bool ownLook = GENERATE(false, true);
    CAPTURE(ownLook);
    Fixture f;
    if (ownLook) {
        f.config.display.shopStyle = "fake"; // a look of its own that does not trade sideways
    }
    PlayerControlConfig& player = f.config.controls[0];
    player.customized = true;
    player.play.left = {Key::J};
    player.play.right = {Key::L};
    player.play.padLeft = {PadButton::LeftBumper};
    player.play.padRight = {PadButton::RightBumper};
    CharacterSave buyer;
    buyer.name = "LOOKV";
    buyer.gold = 5000;
    buyer.progress().inventory.addKeys(1);
    const std::array<PartyMember, 1> members{{{0, buyer}}};
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, members, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    REQUIRE(scene.lookId() == (ownLook ? "fake" : ""));
    const ShopLane& lane = scene.session().lanes()[0];
    const usize key = rowOfType(scene, ShopItem::kKey);
    REQUIRE(scene.focusOnline(0, key));
    scene.update(2, {}); // Dark Legacy's list has stopped scrolling
    test::MenuPresses hands{Device::Dpad};
    const auto press = [&](std::initializer_list<Key> keys,
                           std::initializer_list<PadButton> buttons = {}) {
        ShopSession::Inputs inputs{};
        inputs[0] = hands.pressBound(f.config, keys, buttons);
        scene.update(1.0 / 60, inputs);
        return scene.lastSounds();
    };
    const auto untouched = [&] {
        return lane.cursor == key && lane.member.save.gold == 5000 &&
               lane.member.save.progress().inventory.keys == 1;
    };
    CHECK(press({Key::L}).empty());
    CHECK(untouched());
    CHECK(press({Key::J}).empty());
    CHECK(untouched());
    CHECK(press({}, {PadButton::RightBumper}).empty());
    CHECK(untouched());
    CHECK(press({}, {PadButton::LeftBumper}).empty());
    CHECK(untouched());
}

TEST_CASE("right and left steer every other look, and Dark Legacy's hidden list holds only its "
          "own look's presses",
          "[shop][shop-look][input][assets]") {
    const bool ownLook = GENERATE(false, true);
    CAPTURE(ownLook);
    Fixture f;
    if (ownLook) {
        f.config.display.shopStyle = "fake"; // a look of its own that does not trade sideways
    }
    CharacterSave buyer;
    buyer.name = "LOOKT";
    buyer.gold = 5000;
    const std::array<PartyMember, 1> members{{{0, buyer}}};
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, members, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    REQUIRE(scene.lookId() == (ownLook ? "fake" : ""));
    const ShopLane& lane = scene.session().lanes()[0];
    test::MenuPresses hands{Device::Keyboard};
    const auto press = [&](std::initializer_list<Way> ways, test::MenuPresses::Button button) {
        ShopSession::Inputs inputs{};
        inputs[0] = hands.press(f.config, ways, button);
        scene.update(1.0 / 60, inputs);
    };
    const usize key = rowOfType(scene, ShopItem::kKey);
    press({Way::Right}, test::MenuPresses::Button::None);
    CHECK(lane.cursor == key);
    press({Way::Left}, test::MenuPresses::Button::None);
    CHECK(lane.cursor == 0);
    CHECK(lane.member.save.gold == 5000);
    // A row half way down the list: Dark Legacy's list scrolls there for a while.
    const usize potion = rowOfType(scene, ShopItem::kPotion);
    REQUIRE(scene.focusOnline(0, potion));
    press({}, test::MenuPresses::Button::Select);
    const s32 price = scene.session().catalog().items()[potion].price;
    // Seen scrolling, it holds the purchase; a look that shows the row takes it at once.
    CHECK(lane.member.save.gold == (ownLook ? 5000 - price : 5000));
    scene.update(2, {});
    press({}, test::MenuPresses::Button::Select);
    CHECK(lane.member.save.gold == (ownLook ? 5000 - (2 * price) : 5000 - price));
}

TEST_CASE("a look's own list holds this peer's trades while its rows move, by key and by mouse",
          "[shop][shop-look][input][mouse][online-shop][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    CharacterSave buyer;
    buyer.name = "LOOKM";
    buyer.gold = 5000;
    buyer.progress().inventory.addKeys(1);
    const std::array<PartyMember, 1> members{{{0, buyer}}};
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, members, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    REQUIRE(scene.lookId() == "fake");
    const ShopLane& lane = scene.session().lanes()[0];
    const usize key = rowOfType(scene, ShopItem::kKey);
    REQUIRE(scene.focusOnline(0, key));
    scene.update(2, {}); // Dark Legacy's list, which this look does not show, has stopped
    f.render(scene);     // the look lays out its Buy and Sell on the key's row
    test::MenuPresses hands{Device::Keyboard};
    enum class Trade : u8 { Enter, Backspace, ClickBuy, ClickSell };
    const auto pressed = [&](Trade trade) {
        using Button = test::MenuPresses::Button;
        MenuInput input = hands.press(f.config, {},
                                      trade == Trade::Enter       ? Button::Select
                                      : trade == Trade::Backspace ? Button::Sell
                                                                  : Button::None);
        if (trade == Trade::ClickBuy || trade == Trade::ClickSell) {
            const Rect control =
                trade == Trade::ClickBuy ? test::FakeShopLook::kBuy : test::FakeShopLook::kSell;
            input.pointer = Vec2{control.x + 5, control.y + 5};
            input.pointerPressed = true;
        }
        return input;
    };
    const auto traded = [&](Trade trade) {
        const s32 gold = lane.member.save.gold;
        ShopSession::Inputs inputs{};
        inputs[0] = pressed(trade);
        scene.update(0, inputs);
        return lane.member.save.gold != gold;
    };
    const auto sent = [&](Trade trade) {
        MenuInput input = scene.captureLocalInput(0, pressed(trade), 0);
        const auto focus = scene.captureOnlinePointer(0, input);
        // A click finds the key's row either way.
        CHECK(focus.value_or(key) == key);
        return input;
    };
    constexpr std::array kTrades{Trade::Enter, Trade::Backspace, Trade::ClickBuy, Trade::ClickSell};
    // While the look's rows move, every trade this peer presses is let go, here and for the room.
    f.styles.record.moving[0] = true;
    for (const Trade trade : kTrades) {
        CAPTURE(static_cast<s32>(trade));
        CHECK_FALSE(traded(trade));
        const MenuInput input = sent(trade);
        CHECK_FALSE(input.select);
        CHECK_FALSE(input.back);
    }
    CHECK(lane.cursor == key);
    CHECK(lane.member.save.progress().inventory.keys == 1);
    // At rest each is made at once, and goes to the room as a trade on the row shown.
    f.styles.record.moving[0] = false;
    for (const Trade trade : kTrades) {
        CAPTURE(static_cast<s32>(trade));
        const MenuInput input = sent(trade);
        CHECK(input.select != input.back);
        CHECK(input.rowShown);
        CHECK(traded(trade));
    }
    // Two keys bought and two sold back.
    const s32 price = scene.session().catalog().items()[key].price;
    CHECK(lane.member.save.progress().inventory.keys == 1);
    CHECK(lane.member.save.gold == 5000 - (2 * (price - (price * 3 / 4))));
}

TEST_CASE("a click on the cursor's row trades it where the mouse could not move the cursor, "
          "refused as a key's press is",
          "[shop][shop-look][mouse][online-shop][assets]") {
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.sideways = true;
    CharacterSave buyer;
    buyer.name = "LOOKR";
    buyer.gold = 100; // a key's price, below
    const std::array<PartyMember, 1> members{{{0, buyer}}};
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, members, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    const ShopLane& lane = scene.session().lanes()[0];
    const usize key = rowOfType(scene, ShopItem::kKey);
    const ShopItem& item = scene.session().catalog().items()[key];
    REQUIRE(item.price == buyer.gold);
    test::MenuPresses hands{Device::Keyboard};
    const auto press = [&](std::initializer_list<Way> ways) {
        ShopSession::Inputs inputs{};
        inputs[0] = hands.press(f.config, ways);
        scene.update(1.0 / 60, inputs);
    };
    // The key bought and sold back in place: the purse is short of another and none is held,
    // so the cursor could not be moved to it, yet there it stays.
    press({Way::Down});
    REQUIRE(lane.cursor == key);
    press({Way::Right});
    press({Way::Left});
    REQUIRE(lane.member.save.progress().inventory.keys == 0);
    REQUIRE(lane.cursor == key);
    REQUIRE_FALSE(lane.selectable(item));
    const s32 gold = lane.member.save.gold;
    f.render(scene); // the look lays out its Buy and Sell on the key's row
    for (const Rect control : {test::FakeShopLook::kBuy, test::FakeShopLook::kSell}) {
        CAPTURE(control.x);
        const auto click = [&] {
            MenuInput input = hands.press(f.config, {});
            input.pointer = Vec2{control.x + 5, control.y + 5};
            input.pointerPressed = true;
            return input;
        };
        // Here a click on either is refused, as right and left are.
        ShopSession::Inputs inputs{};
        inputs[0] = click();
        scene.update(0, inputs);
        CHECK(scene.lastSounds() == Sounds{"S_NO"});
        CHECK(lane.cursor == key);
        CHECK(lane.member.save.gold == gold);
        // Online it goes to the room as a trade in place on no row, under the cursor seen.
        MenuInput sent = scene.captureLocalInput(0, click(), 0);
        CHECK_FALSE(scene.captureOnlinePointer(0, sent).has_value());
        CHECK(sent.select == (control == test::FakeShopLook::kBuy));
        CHECK(sent.back == (control == test::FakeShopLook::kSell));
        CHECK(sent.tradeInPlace);
    }
}

TEST_CASE("a step from the room is never read again through this peer's look",
          "[shop][shop-look][online-shop][input][assets]") {
    const bool committed = GENERATE(false, true);
    CAPTURE(committed);
    Fixture f;
    f.config.display.shopStyle = "fake";
    f.styles.sideways = true;
    CharacterSave buyer;
    buyer.name = "LOOKU";
    buyer.gold = 5000;
    const std::array<PartyMember, 1> members{{{0, buyer}}};
    AfterLevelScene scene;
    REQUIRE(scene.open(f.device, f.context, members, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    // A right the room agreed on, read by a peer whose look steers with it: no devices of
    // this peer's are in it, so it steers here too.
    ShopSession::Inputs step{};
    step[0].right = true;
    ShopSession::Inputs accepted{};
    scene.update(1.0 / 60, step, nullptr, &accepted, committed);
    CHECK(scene.session().lanes()[0].cursor == rowOfType(scene, ShopItem::kKey));
    CHECK(scene.session().lanes()[0].member.save.gold == 5000);
    CHECK(accepted[0].right);
    CHECK_FALSE(accepted[0].select);
}

TEST_CASE("peers whose looks differ stay in step while one of them trades sideways",
          "[shop][shop-look][online-shop][input][assets]") {
    // The guest trades with the menus' right and left, or with its player's own walking right
    // and left, which only the guest's settings bind.
    const bool walking = GENERATE(false, true);
    CAPTURE(walking);
    Fixture f;
    f.party[1].save.gold = 150; // seat 2: a key, and too little for another
    // The host, seat 0's peer, draws Dark Legacy's look; the guest, seat 2's, one that trades
    // with right and left.
    GameServices hostServices = f.context;
    hostServices.shopStyles = nullptr;
    GameConfig hostConfig = f.config;
    hostServices.config = &hostConfig;
    f.config.display.shopStyle = "fake";
    f.styles.sideways = true;
    if (walking) {
        PlayerControlConfig& player = f.config.controls[0];
        player.customized = true;
        player.play.left = {Key::J};
        player.play.right = {Key::L};
    }
    AfterLevelScene host;
    AfterLevelScene guest;
    REQUIRE(
        host.open(f.device, hostServices, f.party, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    REQUIRE(guest.open(f.device, f.context, f.party, {}, {1000, 100, 1000}, "G1", ShopVisit::Shop));
    REQUIRE(host.lookId().empty());
    REQUIRE(guest.lookId() == "fake");
    const auto relay = [](ShopSync& from, ShopSync& to, u8 peer) {
        while (!from.outgoing().empty()) {
            REQUIRE(to.receive(peer, from.outgoing().front().bytes) ==
                    ShopSync::Admission::Accepted);
            from.sent();
        }
    };
    const ShopSetup setup{1, 2, false, {}, {1000, 100, 1000}, {}};
    const std::array<u8, 4> owners{1, 0, 2, 0};
    const std::array<u32, 4> grants{11, 0, 22, 0};
    ShopSync hostSync;
    ShopSync guestSync;
    hostSync.begin(5, 1, owners, grants, &setup);
    guestSync.begin(5, 2, owners, grants);
    relay(hostSync, guestSync, 1);
    const auto laneOf = [](const AfterLevelScene& scene, s32 seat) -> const ShopLane& {
        const auto& lanes = scene.session().lanes();
        const auto found =
            std::ranges::find(lanes, seat, [](const ShopLane& lane) { return lane.member.player; });
        REQUIRE(found != lanes.end());
        return *found;
    };
    // Each peer reads its own seat through its own look, its first input slot standing for
    // the seat, and samples it for the host, as NativeOnlinePlay::updateShop does.
    const auto capture = [&](AfterLevelScene& scene, ShopSync& sync, u8 seat, MenuInput input) {
        const ShopLane& lane = laneOf(scene, seat);
        if (lane.phase == ShopPhase::Shopping) {
            input = scene.captureLocalInput(seat, std::move(input), 0);
        }
        const auto focus = scene.captureOnlinePointer(seat, input);
        REQUIRE(sync.sample(seat, input, focus ? static_cast<s32>(*focus) : -1,
                            static_cast<u8>(lane.phase), lane.cursor));
    };
    test::MenuPresses hostHands{Device::Keyboard};
    test::MenuPresses guestHands{Device::Keyboard};
    const auto guestPress = [&](std::initializer_list<Way> ways) {
        const bool sideways =
            ways.size() == 1 && (*ways.begin() == Way::Left || *ways.begin() == Way::Right);
        if (walking && sideways) {
            return guestHands.pressBound(f.config, {*ways.begin() == Way::Right ? Key::L : Key::J});
        }
        return guestHands.press(f.config, ways);
    };
    ShopSession::Inputs agreed{}; // the host's step, as it admitted it
    const auto tick = [&](std::initializer_list<Way> hostWays,
                          std::initializer_list<Way> guestWays) {
        capture(host, hostSync, 0, hostHands.press(hostConfig, hostWays));
        capture(guest, guestSync, 2, guestPress(guestWays));
        relay(guestSync, hostSync, 2);
        auto step = hostSync.advance();
        REQUIRE(step);
        // The host's admission: a command for a phase or a row its lane has left trades nothing.
        for (usize seat = 0; seat < step->inputs.size(); ++seat) {
            if (step->observedPhase[seat] == 255) {
                continue;
            }
            const ShopLane& lane = laneOf(host, static_cast<s32>(seat));
            if (step->observedPhase[seat] != static_cast<u8>(lane.phase)) {
                step->inputs[seat] = {};
            } else if (step->focus[seat] == -1 && step->observedCursor[seat] != lane.cursor) {
                step->inputs[seat].select = step->inputs[seat].back = false;
            }
        }
        agreed = step->inputs;
        host.update(1.0 / 60, step->inputs, &step->potions, &step->inputs, false);
        REQUIRE(hostSync.publish(*step));
        relay(hostSync, guestSync, 1);
        while (const auto shown = guestSync.take()) {
            guest.update(1.0 / 60, shown->inputs, &shown->potions, nullptr, true);
        }
        for (const s32 seat : {0, 2}) {
            CAPTURE(seat);
            const ShopLane& seen = laneOf(host, seat);
            const ShopLane& kept = laneOf(guest, seat);
            CHECK(seen.phase == kept.phase);
            CHECK(seen.cursor == kept.cursor);
            CHECK(seen.member.save.toJson() == kept.member.save.toJson());
        }
    };
    const usize key = rowOfType(host, ShopItem::kKey);
    // Right steers the host's seat as Dark Legacy's does; the guest's seat moves to the key.
    tick({Way::Right}, {Way::Down});
    CHECK(laneOf(host, 0).cursor == key);
    CHECK(laneOf(host, 2).cursor == key);
    // The guest's right buys a key where its cursor is, on both peers, and stays there: the
    // host is sent a buy in place, whichever right it was and whatever the host's settings.
    tick({}, {Way::Right});
    CHECK(agreed[2].select);
    CHECK(agreed[2].tradeInPlace);
    CHECK_FALSE(agreed[2].right);
    CHECK(laneOf(guest, 2).member.save.progress().inventory.keys == 1);
    CHECK(laneOf(guest, 2).member.save.gold == 50);
    tick({}, {Way::Right}); // short of another: refused, the key kept
    CHECK(laneOf(guest, 2).cursor == key);
    CHECK(laneOf(guest, 2).member.save.gold == 50);
    tick({}, {Way::Left});
    CHECK(agreed[2].back);
    CHECK(agreed[2].tradeInPlace);
    CHECK(laneOf(host, 2).member.save.progress().inventory.keys == 0);
    CHECK(laneOf(host, 2).member.save.gold == 125);
    CHECK(laneOf(host, 2).cursor == key);
    // The host's own right still steers its seat on, buying nothing.
    tick({Way::Right}, {});
    CHECK(laneOf(guest, 0).cursor > key);
    CHECK(laneOf(guest, 0).member.save.gold == 5000);
}

} // namespace
