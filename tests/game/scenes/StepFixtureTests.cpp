#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "FakeGameServices.h"
#include "FakeMechanic.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/scenes/play/PlayCombatFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::FixturePlay;
using test::StepFixture;

constexpr u64 kItTick = 64;
constexpr u64 kGruntsTick = 70;
constexpr u64 kLastTick = 130;

struct TypedSpawn {
    std::string_view line;
    s32 kind = 0;
    usize count = 0;
    std::string_view reply;
};
constexpr TypedSpawn kItSpawn{"spawn it", kItKind, 1, "Spawned 1 IT at tier 1"};
constexpr TypedSpawn kGruntSpawn{"spawn gru 1 2", kGruntKind, 2, "Spawned 2 GRU at tier 1"};

struct Moment {
    NativeStateDigest::Digest digest{};
    std::vector<StepFixture::Body> bodies;
    bool operator==(const Moment&) const = default;
};

Moment momentOf(StepFixture& fixture) {
    return {fixture.digest(), fixture.bodies()};
}

PlayScene::Inputs sticks(u64 tick, bool wrong) {
    constexpr std::array<Vec2, 4> kDirections{Vec2{0, 1}, Vec2{1, 0}, Vec2{0, -1}, Vec2{-1, 0}};
    PlayScene::Inputs inputs{};
    for (usize seat = 0; seat < 2; ++seat) {
        inputs[seat].move = {kDirections[((tick / 20) + seat + (wrong ? 2 : 0)) % 4], 1};
    }
    return inputs;
}

StepFixture::Turn rightTurn(u64 tick) {
    StepFixture::Turn turn{{}, sticks(tick, false)};
    if (tick == kItTick) {
        turn.lines.push_back({0, "spawn it"});
    }
    if (tick == kGruntsTick) {
        turn.lines.push_back({1, "spawn gru 1 3"});
    }
    return turn;
}

StepFixture::Turn wrongTurn(u64 tick, bool first) {
    StepFixture::Turn turn{{}, sticks(tick, true)};
    if (first) {
        turn.lines.push_back({0, "spawn gru 1 1"});
    }
    return turn;
}

std::map<u64, Moment> playUnbroken(StepFixture& fixture) {
    std::map<u64, Moment> moments;
    fixture.enter();
    while (fixture.tick() < kLastTick) {
        fixture.play(rightTurn(fixture.tick() + 1));
        moments[fixture.tick()] = momentOf(fixture);
    }
    return moments;
}

void replayAfterWrongBranches(const std::filesystem::path& root,
                              const StepFixture::Options& options) {
    constexpr u64 kFirstWindow = 67;
    constexpr u64 kArtLoaded = 71;
    constexpr u64 kDeepest = 8;
    const auto unbroken = std::make_unique<StepFixture>(root, options);
    const auto moments = playUnbroken(*unbroken);
    REQUIRE(moments.at(kGruntsTick).bodies.size() == 4);
    REQUIRE(moments.at(kLastTick).bodies.back() != moments.at(kGruntsTick).bodies.back());

    const auto rewound = std::make_unique<StepFixture>(root, options);
    rewound->enter();
    u32 textures = 0;
    while (rewound->tick() < kLastTick) {
        const u64 tick = rewound->tick() + 1;
        rewound->play(rightTurn(tick));
        if (tick < kFirstWindow) {
            continue;
        }
        const u64 depth = (tick * 3 % kDeepest) + 1;
        const u64 first = tick + 1 - depth;
        CAPTURE(tick, depth);
        REQUIRE(rewound->rewindBefore(first));
        for (u64 wrong = first; wrong <= tick; ++wrong) {
            rewound->play(wrongTurn(wrong, wrong == first));
        }
        REQUIRE(rewound->digest() != moments.at(tick).digest);
        REQUIRE(rewound->rewindBefore(first));
        for (u64 again = first; again <= tick; ++again) {
            CAPTURE(again);
            rewound->play(rightTurn(again));
            REQUIRE(rewound->bodies() == moments.at(again).bodies);
            REQUIRE(rewound->digest() == moments.at(again).digest);
        }
        if (tick == kArtLoaded) {
            textures = rewound->texturesCreated();
        }
    }
    CHECK(rewound->texturesCreated() == textures);
}

TEST_CASE("two scenes on one written stage agree after the same typed lines",
          "[game][play-scene][step-fixture][local-rewind]") {
    const auto root = test::SyntheticStageBuilder("step-fixture-twins").everything().root();
    const auto one = std::make_unique<StepFixture>(root);
    const auto other = std::make_unique<StepFixture>(root);
    CHECK(one->digest() == other->digest());
    while (one->tick() < kLastTick) {
        const auto turn = rightTurn(one->tick() + 1);
        CAPTURE(one->tick());
        REQUIRE(one->play(turn) == other->play(turn));
        REQUIRE(one->bodies() == other->bodies());
        REQUIRE(one->digest() == other->digest());
    }
}

TEST_CASE("a typed spawn stands its bodies on the floor ahead of the seat that typed it",
          "[game][play-scene][step-fixture]") {
    const auto spawn = GENERATE(kItSpawn, kGruntSpawn);
    const u8 seat = GENERATE(u8{0}, u8{1});
    CAPTURE(spawn.line, seat);
    const auto fixture = std::make_unique<StepFixture>(
        test::SyntheticStageBuilder("step-fixture-places").everything().root());
    fixture->enter();
    const Vec3 typist = fixture->scene().actor(seat)->position();

    CHECK(fixture->say(std::string(spawn.line), seat) == spawn.reply);

    const auto bodies = fixture->bodies();
    REQUIRE(bodies.size() == spawn.count);
    for (usize i = 0; i < bodies.size(); ++i) {
        CAPTURE(i);
        CHECK(bodies[i].kind == spawn.kind);
        CHECK(bodies[i].tier == 1);
        CHECK(bodies[i].health > 0);
        CHECK_THAT(bodies[i].position.x, Catch::Matchers::WithinAbs(typist.x, 1e-3));
        CHECK_THAT(bodies[i].position.y, Catch::Matchers::WithinAbs(0, 1e-3));
        CHECK_THAT(bodies[i].position.z,
                   Catch::Matchers::WithinAbs(typist.z + 6 + (3 * static_cast<f32>(i)), 1e-3));
    }
}

TEST_CASE("a rewind to the tick before a typed spawn takes back its bodies and the kind it "
          "admitted",
          "[game][play-scene][step-fixture][local-rewind]") {
    const auto spawn = GENERATE(kItSpawn, kGruntSpawn);
    CAPTURE(spawn.line);
    const std::string line(spawn.line);
    const auto fixture = std::make_unique<StepFixture>(
        test::SyntheticStageBuilder("step-fixture-taken-back").everything().root());
    fixture->enter();
    const auto before = fixture->digest();
    const u64 typed = fixture->tick() + 1;
    REQUIRE_FALSE(fixture->scene().enemies().kindLoaded(spawn.kind));

    REQUIRE(fixture->say(line) == spawn.reply);
    const auto spawned = momentOf(*fixture);
    REQUIRE(spawned.bodies.size() == spawn.count);
    REQUIRE(fixture->scene().enemies().kindLoaded(spawn.kind));

    REQUIRE(fixture->rewindBefore(typed));
    CHECK(fixture->tick() == typed - 1);
    CHECK(fixture->bodies().empty());
    CHECK_FALSE(fixture->scene().enemies().kindLoaded(spawn.kind));
    CHECK(fixture->digest() == before);

    fixture->play();
    CHECK(fixture->bodies().empty());
    CHECK(fixture->digest() != spawned.digest);

    REQUIRE(fixture->rewindBefore(typed));
    REQUIRE(fixture->say(line, 1) == spawn.reply);
    CHECK(fixture->digest() != spawned.digest);

    REQUIRE(fixture->rewindBefore(typed));
    REQUIRE(fixture->say(line) == spawn.reply);
    CHECK(momentOf(*fixture) == spawned);
}

TEST_CASE("typed spawns replayed after a wrong branch of one to eight ticks match a scene that "
          "never rewound",
          "[game][play-scene][step-fixture][local-rewind]") {
    replayAfterWrongBranches(
        test::SyntheticStageBuilder("step-fixture-branches").everything().root(), {});
}

TEST_CASE("a typed spawn rewinds during the entrance",
          "[game][play-scene][step-fixture][local-rewind]") {
    constexpr s32 kTicksBefore = 9;
    constexpr s32 kBranch = 3;
    const std::string line(kGruntSpawn.line);
    const auto root = test::SyntheticStageBuilder("step-fixture-entrance").everything().root();
    const auto unbroken = std::make_unique<StepFixture>(root);
    const auto rewound = std::make_unique<StepFixture>(root);
    unbroken->idle(kTicksBefore);
    rewound->idle(kTicksBefore);
    const u64 typed = rewound->tick() + 1;
    REQUIRE(unbroken->say(line) == kGruntSpawn.reply);
    const auto born = unbroken->bodies();
    REQUIRE(born.size() == kGruntSpawn.count);

    REQUIRE(rewound->say(line) == kGruntSpawn.reply);
    rewound->idle(kBranch);
    REQUIRE(rewound->rewindBefore(typed));
    CHECK(rewound->bodies().empty());
    rewound->idle(kBranch);
    REQUIRE(rewound->rewindBefore(typed));
    REQUIRE(rewound->scene().spawning());
    REQUIRE(rewound->say(line) == kGruntSpawn.reply);
    REQUIRE(rewound->bodies() == born);
    REQUIRE(rewound->digest() == unbroken->digest());

    while (unbroken->tick() < kLastTick) {
        unbroken->play();
        rewound->play();
        CAPTURE(unbroken->tick());
        REQUIRE(rewound->bodies() == unbroken->bodies());
        REQUIRE(rewound->digest() == unbroken->digest());
    }
    REQUIRE(unbroken->bodies().size() == kGruntSpawn.count);
    CHECK(unbroken->bodies().front().position != born.front().position);
}

TEST_CASE("a typed spawn without a floor under it stands no body",
          "[game][play-scene][step-fixture]") {
    const auto root = test::SyntheticStageBuilder("step-fixture-floorless")
                          .level(false)
                          .hudArt()
                          .weapons()
                          .powerups()
                          .grunt()
                          .root();
    const auto fixture = std::make_unique<StepFixture>(root);
    CHECK(fixture->say("spawn it") == "Spawned 0 IT at tier 1");
    CHECK(fixture->say("spawn gru 1 2") == "Spawned 0 GRU at tier 1");
    CHECK(fixture->bodies().empty());
}

TEST_CASE("a mechanic that answers nothing leaves the owners before it alone and rewinds with the "
          "spawn",
          "[game][play-scene][step-fixture][local-rewind]") {
    const StepFixture::Options silent{.silentMechanic = true};
    const auto root = test::SyntheticStageBuilder("step-fixture-silent").everything().root();
    const auto plain = std::make_unique<StepFixture>(root);
    const auto overlaid = std::make_unique<StepFixture>(root, silent);
    while (plain->tick() < kLastTick) {
        const auto turn = rightTurn(plain->tick() + 1);
        CAPTURE(plain->tick());
        REQUIRE(overlaid->play(turn) == plain->play(turn));
        REQUIRE(overlaid->bodies() == plain->bodies());
        REQUIRE(overlaid->digestBefore("mechanics") == plain->digestBefore("mechanics"));
        REQUIRE(overlaid->digest() != plain->digest());
    }

    replayAfterWrongBranches(root, silent);
}

TEST_CASE("the digest before the mechanics notices a mechanic that hastens the swarm",
          "[game][play-scene][step-fixture]") {
    const auto root = test::SyntheticStageBuilder("step-fixture-hastened").everything().root();
    const auto plain = std::make_unique<StepFixture>(root);
    const auto hastened =
        std::make_unique<StepFixture>(root, StepFixture::Options{.silentMechanic = true});
    REQUIRE(test::FakeMechanic::made().size() == 1);
    test::FakeMechanic::made().front()->answers.tuning.speedScale = 2;

    while (plain->tick() < kLastTick) {
        const auto turn = rightTurn(plain->tick() + 1);
        CAPTURE(plain->tick());
        REQUIRE(hastened->play(turn) == plain->play(turn));
        if (plain->tick() < kItTick) {
            REQUIRE(hastened->digestBefore("mechanics") == plain->digestBefore("mechanics"));
        }
    }
    CHECK(hastened->bodies() != plain->bodies());
    CHECK(hastened->digestBefore("mechanics") != plain->digestBefore("mechanics"));
}

std::unique_ptr<StepFixture> enteredOffline(const std::filesystem::path& root, u32 tickRate = 60) {
    auto fixture = std::make_unique<StepFixture>(
        root, StepFixture::Options{.play = FixturePlay::Offline, .tickRate = tickRate});
    fixture->enter();
    return fixture;
}

TEST_CASE("an offline fixture plays a typed spawn as the shared one does",
          "[game][play-scene][step-fixture]") {
    const auto spawn = GENERATE(kItSpawn, kGruntSpawn);
    const u8 seat = GENERATE(u8{0}, u8{1});
    CAPTURE(spawn.line, seat);
    const auto root = test::SyntheticStageBuilder("step-fixture-offline").everything().root();
    const auto shared = std::make_unique<StepFixture>(root);
    shared->enter();
    const auto offline = enteredOffline(root);
    REQUIRE(offline->tick() == shared->tick());

    CHECK(shared->say(std::string(spawn.line), seat) == spawn.reply);
    CHECK(offline->say(std::string(spawn.line), seat) == spawn.reply);

    CHECK(offline->bodies() == shared->bodies());
    CHECK(offline->bodies().size() == spawn.count);
}

TEST_CASE("an offline fixture answers as the console of a game at one machine",
          "[game][play-scene][step-fixture]") {
    const auto root = test::SyntheticStageBuilder("step-fixture-answers").everything().root();
    const auto shared = std::make_unique<StepFixture>(root);
    const auto offline = enteredOffline(root);
    CHECK(shared->say("spawn gru 1 1 kiln") == "No map named KILN");
    CHECK(offline->say("spawn gru 1 1 kiln") == "No map named KILN; list maps names them");
}

TEST_CASE("two offline fixtures agree after one script", "[game][play-scene][step-fixture]") {
    constexpr u64 kTyped = 10;
    constexpr u64 kPlayed = 120;
    const StepFixture::Options options{.play = FixturePlay::Offline};
    const auto root = test::SyntheticStageBuilder("step-fixture-offline-twins").everything().root();
    const auto one = std::make_unique<StepFixture>(root, options);
    const auto other = std::make_unique<StepFixture>(root, options);
    while (one->tick() < kPlayed) {
        StepFixture::Turn turn{{}, sticks(one->tick() + 1, false)};
        if (one->tick() + 1 == kTyped) {
            turn.lines.push_back({0, std::string(kGruntSpawn.line)});
        }
        REQUIRE(one->play(turn) == other->play(turn));
    }
    CHECK(one->bodies().size() == kGruntSpawn.count);
    CHECK(momentOf(*one) == momentOf(*other));
    other->play();
    CHECK(one->digest() != other->digest());
}

TEST_CASE("an offline step covers up to four ticks", "[game][play-scene][step-fixture]") {
    const s32 ticks = GENERATE(2, 3, 4);
    CAPTURE(ticks);
    const auto root = test::SyntheticStageBuilder("step-fixture-long-steps").everything().root();
    const auto once = enteredOffline(root);
    const auto often = enteredOffline(root);
    const u64 entered = once->tick();
    const f32 onceBefore = once->scene().combat().playSeconds();
    const f32 oftenBefore = often->scene().combat().playSeconds();

    once->play({.lines = {}, .ticks = ticks});
    often->idle(ticks);

    const f32 covered = once->scene().combat().playSeconds() - onceBefore;
    CHECK_THAT(covered, Catch::Matchers::WithinAbs(static_cast<f64>(ticks) / 60, 1e-4));
    CHECK_THAT(often->scene().combat().playSeconds() - oftenBefore,
               Catch::Matchers::WithinAbs(covered, 1e-4));
    CHECK(once->tick() == entered + static_cast<u64>(ticks));
    CHECK(often->tick() == once->tick());
}

TEST_CASE("an offline fixture plays at another tick rate", "[game][play-scene][step-fixture]") {
    const u32 tickRate = GENERATE(30U, 60U, 120U);
    CAPTURE(tickRate);
    const auto root = test::SyntheticStageBuilder("step-fixture-tick-rate").everything().root();
    const auto fixture = enteredOffline(root, tickRate);
    const f32 before = fixture->scene().combat().playSeconds();
    fixture->play();
    CHECK_THAT(fixture->scene().combat().playSeconds() - before,
               Catch::Matchers::WithinAbs(1.0 / tickRate, 1e-4));
}

TEST_CASE("a fixture opens a stage under another name", "[game][play-scene][step-fixture]") {
    const auto root =
        test::SyntheticStageBuilder("step-fixture-renamed", "KILN").everything().realm().root();
    const auto fixture = std::make_unique<StepFixture>(
        root, StepFixture::Options{.play = FixturePlay::Offline, .stage = "KILN"});
    REQUIRE(fixture->scene().world() != nullptr);
    CHECK(fixture->scene().world()->ref().name == "KILN");
    CHECK(fixture->say("spawn object floor kiln") == "Stood FLOOR of KILN");
}

TEST_CASE("a fixture without its realm's file opens another name but has no catalogue",
          "[game][play-scene][step-fixture]") {
    const auto root =
        test::SyntheticStageBuilder("step-fixture-unlisted", "KILN").everything().root();
    const auto fixture = std::make_unique<StepFixture>(
        root, StepFixture::Options{.play = FixturePlay::Offline, .stage = "KILN"});
    REQUIRE(fixture->scene().world() != nullptr);
    CHECK(fixture->scene().world()->ref() == test::SyntheticStageBuilder::levelRef("KILN"));
    CHECK(fixture->say("spawn object floor kiln") == "No map named KILN; list maps names them");
}

TEST_CASE("a fixture leaves as many free slots as it is asked for",
          "[game][play-scene][step-fixture]") {
    const auto play = GENERATE(FixturePlay::Shared, FixturePlay::Offline);
    CAPTURE(play);
    const auto fixture = std::make_unique<StepFixture>(
        test::SyntheticStageBuilder("step-fixture-crowd").everything().root(),
        StepFixture::Options{.play = play});
    fixture->enter();
    const Enemies& enemies = fixture->scene().enemies();
    const s32 most = enemies.most();
    REQUIRE(most > 2);

    CHECK(fixture->fillPool(2) == most - 2);
    CHECK(static_cast<s32>(enemies.count()) == most - 2);
    CHECK(fixture->fillPool(2) == 0);
    CHECK(fixture->fillPool(0) == 2);
    CHECK(static_cast<s32>(enemies.count()) == most);

    const auto bodies = fixture->bodies();
    CHECK(static_cast<s32>(bodies.size()) == most);
    for (const auto& body : bodies) {
        CHECK(body.kind == kGruntKind);
        CHECK(body.health > 0);
    }
}

TEST_CASE("filling the pool stops at the console's limit in shared play alone",
          "[game][play-scene][step-fixture]") {
    constexpr s32 kStood = 250;
    const auto play = GENERATE(FixturePlay::Shared, FixturePlay::Offline);
    CAPTURE(play);
    const auto fixture = std::make_unique<StepFixture>(
        test::SyntheticStageBuilder("step-fixture-spent").everything().realm().root(),
        StepFixture::Options{.play = play});
    fixture->enter();
    for (s32 object = 0; object < kStood; ++object) {
        REQUIRE(fixture->say("spawn object floor") == "Stood FLOOR of TEST");
    }
    const s32 most = fixture->scene().enemies().most();
    const s32 left = static_cast<s32>(ConsoleStageFacade::kMaximumConsoleSpawns) - kStood;
    REQUIRE(most > left);
    CHECK(fixture->fillPool(0) == (play == FixturePlay::Shared ? left : most));
}

TEST_CASE("a fixture plays with the settings it is given", "[game][play-scene][step-fixture]") {
    GameConfig config;
    config.difficulty.level = "hard";
    config.timing.tickRate = 30;
    const auto root = test::SyntheticStageBuilder("step-fixture-settings").everything().root();
    const auto plain = enteredOffline(root);
    const auto chosen = std::make_unique<StepFixture>(
        root, StepFixture::Options{
                  .silentMechanic = true, .play = FixturePlay::Offline, .config = config});
    CHECK(plain->scene().opponents().difficultyGain() == GameConfig{}.difficulty.gain());
    CHECK(chosen->scene().opponents().difficultyGain() == config.difficulty.gain());
    CHECK(config.difficulty.gain() != GameConfig{}.difficulty.gain());
    CHECK(test::FakeMechanic::made().size() == 1);

    chosen->enter();
    const f32 before = chosen->scene().combat().playSeconds();
    chosen->play();
    CHECK_THAT(chosen->scene().combat().playSeconds() - before,
               Catch::Matchers::WithinAbs(1.0 / 60, 1e-4));
}

TEST_CASE("a fixture plays with the party it is given, also when its stage opens again",
          "[game][play-scene][step-fixture]") {
    CharacterSave save;
    save.name = "GIVEN";
    save.gold = 321;
    const auto fixture = std::make_unique<StepFixture>(
        test::SyntheticStageBuilder("step-fixture-party").everything().root(),
        StepFixture::Options{.party = std::vector{PartyMember{.player = 2, .save = save}}});
    for (s32 openings = 0; openings < 2; ++openings) {
        const std::vector<PartyMember> party = fixture->scene().party();
        REQUIRE(party.size() == 1);
        CHECK(party.front().player == 2);
        CHECK(party.front().save.name == "GIVEN");
        CHECK(party.front().save.gold == 321);
        fixture->reopen();
    }
}

TEST_CASE("a fixture hands the links it is given to the scene",
          "[game][play-scene][step-fixture]") {
    test::RecordingHaptics haptics;
    StepFixture::Options options{.play = FixturePlay::Offline};
    options.links.haptics = &haptics;
    const auto fixture = std::make_unique<StepFixture>(
        test::SyntheticStageBuilder("step-fixture-links").everything().root(), options);
    const s32 before = haptics.stops;
    fixture->scene().close();
    CHECK(haptics.stops > before);
}

TEST_CASE("an offline fixture does not rewind", "[game][play-scene][step-fixture]") {
    const auto fixture =
        enteredOffline(test::SyntheticStageBuilder("step-fixture-forward").everything().root());
    REQUIRE(fixture->say(std::string(kGruntSpawn.line)) == kGruntSpawn.reply);
    const u64 played = fixture->tick();
    const auto before = momentOf(*fixture);
    for (const u64 tick : {played + 1, played, played - 1, u64{1}}) {
        CAPTURE(tick);
        CHECK_FALSE(fixture->rewindBefore(tick));
        CHECK(fixture->tick() == played);
        CHECK(momentOf(*fixture) == before);
    }
}

} // namespace
