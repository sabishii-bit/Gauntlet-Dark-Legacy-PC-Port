#include <format>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/online/NativeRoom.h"
#include "game/online/SecretReturnCommand.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::NativeRoom;

void travel(NativeRoom& room, const std::string& command, std::string_view destination) {
    const auto before = room.epoch();
    REQUIRE(room.hostMatch().requestConsole({0, command}));
    for (u32 frame = 0; frame < 1800 && room.epoch() == before; ++frame) {
        room.step();
    }
    REQUIRE(room.epoch() > before);
    room.arrive(destination);
}

TEST_CASE("a resumed stage keeps its opening and exactly one applied secret return",
          "[native-secret][secret-return][assets]") {
    NativeRoom room({.machines = 1, .initialLevel = "G1"});
    auto& play = room.host().play;
    const auto* parent = play.scene();
    const auto* opening = play.stageOpening();
    REQUIRE(opening);
    REQUIRE_FALSE(play.stageReturn());
    const Vec3 start = parent->actor(0)->position();
    travel(room, "goto S4", "S4");
    REQUIRE_FALSE(play.stageReturn());
    REQUIRE(room.hostMatch().requestConsole({0, "god"}));
    REQUIRE(room.hostMatch().requestConsole({0, "get gold 50"}));
    for (u32 tick = 0; tick < 30; ++tick) {
        room.step();
    }
    const auto gold = play.scene()->actor(0)->save().gold;
    REQUIRE(gold >= 50);
    const auto total = play.setup()->stopTimeTotal();
    travel(room, std::format("goto G1 {} {} {}", start.x, start.y, start.z), "G1");
    REQUIRE(play.scene() == parent);
    REQUIRE(play.stageOpening() == opening);
    const auto* command = play.stageReturn();
    REQUIRE(command);
    REQUIRE(command->members.size() == 1);
    CHECK(command->members[0].save.gold == gold);
    CHECK(command->cheats[0].god);
    CHECK(command->stopTimeTotal == total);
    REQUIRE(command->relocation);
    CHECK(*command->relocation == start);
    CHECK_FALSE(command->challengeWon);
    CHECK(parent->cheats(0).god);
    CHECK(parent->actor(0)->save().gold == gold);
    CHECK(room.host().store.autoSaves == 0);
    travel(room, "goto G2", "G2");
    CHECK_FALSE(play.stageReturn());
}
}
