#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/assets/TextureSet.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "FakeShopStyles.h"
#include "TestSupport.h"
#include "game/characters/Progression.h"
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

} // namespace
