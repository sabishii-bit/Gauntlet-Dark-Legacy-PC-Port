#include <array>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/characters/CharacterProfile.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Opening = StageOpeningBuilder::Opening;
using Seating = StageOpeningBuilder::Seating;

TEST_CASE("stage seats give this machine its mask and lowest view seat", "[stage-opening]") {
    const auto pair = Seating::of(std::array<u8, 2>{1, 3});
    CHECK(pair.localSeats == 0b1010);
    CHECK(pair.viewSeat == 1);

    const auto reversed = Seating::of(std::array<u8, 2>{3, 0});
    CHECK(reversed.localSeats == 0b1001);
    CHECK(reversed.viewSeat == 0);

    const auto follower = Seating::of({});
    CHECK(follower.localSeats == 0);
    CHECK(follower.viewSeat == -1);
}

TEST_CASE("an opening owns the party, options, live cheats and Stop Time", "[stage-opening]") {
    std::vector<PartyMember> members(1);
    members.front().save.name = "ONE";
    members.front().helpHeard = {1};
    PlayOptions options;
    options.arrivalWorld = 3;
    options.consoleCheats[1].god = true;
    std::array<ConsoleCheats, PlayOptions::kSeats> cheats{};
    cheats[0].noTarget = true;
    const auto opening = Opening::capture(LevelRef::tower(), members, options, cheats, 2.5f);
    members.clear();
    options.arrivalWorld = 0;
    cheats[0] = {};
    CHECK(opening.stage == LevelRef::tower());
    REQUIRE(opening.members.size() == 1);
    CHECK(opening.members.front().save.name == "ONE");
    CHECK(opening.members.front().helpHeard == std::vector<s32>{1});
    CHECK(opening.options.arrivalWorld == 3);
    CHECK(opening.options.consoleCheats[0].noTarget);
    CHECK_FALSE(opening.options.consoleCheats[1].god);
    CHECK(opening.stopTimeTotal == 2.5f);
}

struct Stage {
    LevelWorld world;
    PlayScene scene;
};

TEST_CASE("online openings bank live balances through the same profile as late followers",
          "[stage-opening]") {
    std::array<PartyMember, 2> members{};
    for (usize seat = 0; seat < members.size(); ++seat) {
        auto& member = members[seat];
        member.player = static_cast<s32>(seat);
        member.save.name = "ONE";
        member.save.gold = 123;
        member.save.progress().gold = 17;
        member.save.classUnlock = 15;
        member.helpHeard = {5, 6};
    }
    const auto opening = Opening::capture(LevelRef::tower(), members, {}, {}, 0);
    REQUIRE(opening.members.size() == members.size());
    for (usize seat = 0; seat < members.size(); ++seat) {
        const auto profile = CharacterProfile::capture(members[seat].save);
        REQUIRE(profile);
        CHECK(opening.members[seat].save == profile->gameplayCopy());
        CHECK(opening.members[seat].helpHeard == members[seat].helpHeard);
        CHECK(members[seat].save.progress().gold == 17);
    }
    members[1].save.character = -1;
    CHECK(Opening::capture(LevelRef::tower(), members, {}, {}, 0).members.empty());
}

TEST_CASE("a failed stage load restores the shared Stop Time before reading the world",
          "[stage-opening]") {
    test::FakeRenderDevice device;
    GameServices services;
    services.unpackedRoot = test::scratchDirectory("stage-opening-empty");
    f32 stopTime = 9;
    StageOpeningBuilder builder;
    const auto opening = Opening::capture(LevelRef::tower(), {}, {}, {}, 2);
    auto draft = std::make_unique<Stage>();
    builder.bind(device, services, {.stopTimeTotal = &stopTime});
    REQUIRE_FALSE(builder.build(opening, {}, draft->world, draft->scene));
    CHECK(stopTime == 2);
    builder.clear();
    stopTime = 8;
    REQUIRE_FALSE(builder.build(opening, {}, draft->world, draft->scene));
    CHECK(stopTime == 8);
}

struct Fixture {
    test::FakeRenderDevice device;
    GameConfig config;
    LevelCatalog levels;
    StringTable strings;
    GameServices services;
    f32 stopTime = 0;
    StageOpeningBuilder builder;
    Opening opening;

    Fixture() {
        services.unpackedRoot = test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2")
                                    .parent_path()
                                    .parent_path()
                                    .parent_path();
        REQUIRE(levels.load(services.unpackedRoot));
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        services.config = &config;
        services.strings = &strings;
        services.levels = &levels;
        config.timing.tickRate = 60;
        config.game.expandedShop = false;
        builder.bind(device, services, {.stopTimeTotal = &stopTime});
        const auto level = levels.byName("G1");
        REQUIRE(level);
        std::vector<PartyMember> members;
        for (s32 seat = 0; seat < 2; ++seat) {
            CharacterSave save;
            save.name = "TEST";
            save.character = seat;
            save.color = seat;
            save.progress().health = 5000;
            const auto profile = CharacterProfile::capture(save);
            REQUIRE(profile);
            members.push_back({seat, profile->gameplayCopy()});
        }
        std::array<ConsoleCheats, PlayOptions::kSeats> cheats{};
        cheats[1].god = true;
        PlayOptions options;
        options.welcome = false;
        opening = Opening::capture(*level, members, options, cheats, stopTime);
    }

    std::unique_ptr<Stage> build(Seating seats = {}) {
        auto stage = std::make_unique<Stage>();
        REQUIRE(builder.build(opening, seats, stage->world, stage->scene));
        return stage;
    }
};

void advance(PlayScene& scene) {
    for (u64 tick = 1; tick <= 120; ++tick) {
        PlayScene::Inputs input{};
        input[0].move = {{1, 0}, 0.5f};
        input[1].attack = tick % 30 == 0;
        REQUIRE(scene.recordStep(1, tick, 1.0 / 60, input).outcome == PlayOutcome::Running);
    }
}

TEST_CASE("a follower rebuilds the same native scene with no local seats",
          "[stage-opening][assets]") {
    auto fixture = std::make_unique<Fixture>();
    auto live = fixture->build(Seating::of(std::array<u8, 1>{0}));
    const auto start = live->scene.nativeAgreementDigest();
    REQUIRE(start);
    advance(live->scene);
    const auto played = live->scene.nativeAgreementDigest();
    REQUIRE(played);
    REQUIRE(start != played);
    live.reset();

    fixture->stopTime = 7.5f;
    auto follower = fixture->build();
    REQUIRE(fixture->stopTime == fixture->opening.stopTimeTotal);
    REQUIRE(follower->scene.nativeAgreementDigest() == start);
    advance(follower->scene);
    CHECK(follower->scene.nativeAgreementDigest() == played);
}

TEST_CASE("opening totals and cheats affect the initial agreement digest",
          "[stage-opening][assets]") {
    auto fixture = std::make_unique<Fixture>();
    const auto start = fixture->build()->scene.nativeAgreementDigest();
    REQUIRE(start);
    SECTION("Stop Time") {
        fixture->opening.stopTimeTotal = 7.5f;
    }
    SECTION("seat cheats") {
        fixture->opening.options.consoleCheats[1].god = false;
    }
    const auto changed = fixture->build()->scene.nativeAgreementDigest();
    REQUIRE(changed);
    CHECK(changed != start);
}

TEST_CASE("an online opening applies the room's camera and roster rules",
          "[stage-opening][assets]") {
    const bool solo = GENERATE(false, true);
    auto fixture = std::make_unique<Fixture>();
    fixture->config.multiplayer.soloCamera = solo;
    auto stage = fixture->build(Seating::of(std::array<u8, 1>{1}));
    CHECK(stage->scene.roster().fixedRoster());
    CHECK(stage->scene.roster().localSeats() == 0b10);
    CHECK(stage->scene.cameras().soloCameras() == solo);
    CHECK(stage->scene.cameras().viewSeat() == 1);
}

TEST_CASE("only the Tower offers a catalog and the room keeps its original rows",
          "[stage-opening][assets]") {
    constexpr usize kStandardRows = 34;
    auto fixture = std::make_unique<Fixture>();
    CHECK(fixture->build()->scene.towerShop() == nullptr);
    fixture->opening.stage = LevelRef::tower();
    auto first = fixture->build();
    REQUIRE(first->scene.towerShop());
    CHECK(first->scene.towerShop()->items().size() == kStandardRows);
    first.reset();
    fixture->config.game.expandedShop = true;
    auto rebuilt = fixture->build();
    REQUIRE(rebuilt->scene.towerShop());
    CHECK(rebuilt->scene.towerShop()->items().size() == kStandardRows);
}
}
