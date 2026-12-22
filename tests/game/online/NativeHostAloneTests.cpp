#include <array>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/netplay/NativeAgreement.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativeRoom.h"
#include "game/online/TowerShopVisits.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/AfterLevelScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::NativeRoom;

constexpr u32 kTravelLimit = 1800;
constexpr u32 kShopLimit = 3600;
constexpr u32 kPressPeriod = 60;

void takePortal(NativeRoom& room, std::string_view destination, MatchTransition transition) {
    const auto before = room.epoch();
    for (u32 frame = 0; frame < kTravelLimit && room.epoch() == before; ++frame) {
        REQUIRE(room.placeOnPortal(destination, false));
        room.step();
    }
    REQUIRE(room.epoch() == before + 1);
    const auto& context = room.hostMatch().context();
    REQUIRE(context.transition == transition);
    CHECK(context.sourceEpoch == before);
    CHECK(context.sourceTick > 0);
}

void playMoving(NativeRoom& room, u32 frames) {
    const auto& play = room.host().play;
    const auto before = play.simulatedTick();
    for (u32 frame = 0; frame < frames; ++frame) {
        room.stepMoving();
    }
    REQUIRE(room.allPlaying());
    CHECK(play.simulatedTick() == before + frames);
    CHECK(play.confirmedTick() == play.simulatedTick());
    REQUIRE(room.hostMatch().nativeAgreement());
    CHECK(room.hostMatch().nativeAgreement()->agreedTick() > before);
    CHECK(room.resyncFrames == 0);
    CHECK(room.dropSightings == 0);
}
}

TEST_CASE("A lone host can play in the Tower then enter the Fields and keep playing",
          "[native-online-play][host-alone][assets]") {
    NativeRoom room({.machines = 1, .initialLevel = "L1", .inputDelay = 0});
    playMoving(room, 300);
    takePortal(room, "G1", MatchTransition::Travel);
    room.arrive("G1");
    playMoving(room, 600);
}

TEST_CASE("A lone host exits the Fields through results and shop and saves once on returning",
          "[native-online-play][host-alone][assets]") {
    NativeRoom room({.machines = 1, .initialLevel = "G1"});
    takePortal(room, "G2", MatchTransition::Shop);
    auto& host = room.host();
    for (u32 frame = 0;
         frame < kTravelLimit && host.play.phase() != NativeOnlinePlay::Phase::Shopping; ++frame) {
        room.step();
    }
    REQUIRE(host.play.phase() == NativeOnlinePlay::Phase::Shopping);
    REQUIRE(host.play.shopScene());
    CHECK(host.store.autoSaves == 0);
    const auto shopEpoch = room.epoch();
    for (u32 frame = 0; frame < kShopLimit && room.epoch() == shopEpoch; ++frame) {
        std::array<SessionInputs::Frame, 1> devices{};
        auto& menu = devices.front()[NativeRoom::kDevice].menu;
        menu.start = frame % kPressPeriod == 0;
        menu.select = frame % kPressPeriod == kPressPeriod / 2;
        room.step(devices);
    }
    REQUIRE(room.epoch() == shopEpoch + 1);
    CHECK(room.hostMatch().context().sourceEpoch == shopEpoch);
    CHECK(room.hostMatch().context().sourceTick == 0);
    room.arrive("L1");
    playMoving(room, 60);
    CHECK(host.store.autoSaves == 1);
}

TEST_CASE("A lone host's console travel uses the normal online stage boundaries",
          "[native-online-play][host-alone][assets]") {
    NativeRoom room({.machines = 1});
    REQUIRE(room.hostMatch().setConsolePermissions(true));
    const auto travel = [&room](std::string_view command, std::string_view level) {
        const auto before = room.epoch();
        REQUIRE(room.hostMatch().requestConsole({0, std::string{command}}));
        for (u32 frame = 0; frame < kTravelLimit && before == room.epoch(); ++frame) {
            room.step();
        }
        REQUIRE(room.epoch() == before + 1);
        CHECK(room.hostMatch().context().sourceEpoch == before);
        CHECK(room.hostMatch().context().transition == MatchTransition::Travel);
        room.arrive(level);
        CHECK(room.hostMatch().consolePermissions());
        CHECK(room.host().store.autoSaves == 0);
    };
    travel("goto G2", "G2");
    travel("goto tower", "L1");
}

TEST_CASE("A lone host's Tower shop has one live lane and releases it back to play",
          "[native-online-play][host-alone][assets]") {
    NativeRoom room({.machines = 1});
    const auto epoch = room.epoch();
    auto& play = room.host().play;
    REQUIRE(play.canShop());
    REQUIRE(play.openShop());
    REQUIRE(play.shopLanes().size() == 1);
    CHECK(play.shopLanes().front() ==
          TowerShopLane{.seat = 0, .device = NativeRoom::kDevice, .shops = true});
    REQUIRE(play.towerShopScene());
    REQUIRE(play.towerShopScene()->visiting());
    const auto before = play.simulatedTick();
    for (u32 frame = 0; frame < kShopLimit && play.towerShopScene()->visiting(); ++frame) {
        TowerShopVisits::Inputs menus{};
        menus[0].start = frame == 0;
        menus[0].select = frame > 0 && frame % 2 == 0;
        play.updateShops(1.0 / 60, menus);
        room.step();
        REQUIRE(play.towerShopScene());
    }
    REQUIRE_FALSE(play.towerShopScene()->visiting());
    CHECK(play.shopDevices() == 0);
    CHECK(play.simulatedTick() > before);
    CHECK(room.epoch() == epoch);
    playMoving(room, 60);
}
