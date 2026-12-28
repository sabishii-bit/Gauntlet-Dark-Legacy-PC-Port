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

#include "FakeMechanic.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace {
using namespace gdl;
using namespace gdl::game;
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

} // namespace
