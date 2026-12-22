#include <catch2/catch_test_macros.hpp>

#include "game/rollback/ProbeOptionsBuilder.h"
#include "game/rollback/ProbeWorkloadFactory.h"

namespace {
using namespace gdl;

TEST_CASE("native workload keeps the offline tick stream and generates four local seats",
          "[native-probe]") {
    test::ProbeOptions options;
    options.players = 4;
    const test::ProbeWorkloadFactory combat(options);
    CHECK_FALSE(combat.frame(360)[0].attack);
    CHECK(combat.frame(361)[0].attackPressed);
    CHECK(combat.frame(481)[0].strongAttack);
    CHECK(combat.frame(541)[0].defendPressed);
    CHECK(combat.frame(661)[0].usePotion);
    const auto commands = combat.journal(361);
    REQUIRE(commands.size() == 4);
    for (usize seat = 0; seat < commands.size(); ++seat) {
        CHECK(commands[seat].grant == 1);
        CHECK(commands[seat].seat == seat);
        CHECK(commands[seat].tick == 361);
    }
    CHECK(game::InputPacket::encode(commands) == game::InputPacket::encode(combat.journal(361)));
    options.workload = "idle";
    const auto idle = test::ProbeWorkloadFactory(options).journal(361);
    CHECK(idle[0].magnitude == 0);
    CHECK(idle[0].heldButtons == 0);
    CHECK(idle[0].pressedButtons == 0);
    CHECK_FALSE(idle[0].aimDirection);
}

TEST_CASE("native mouse workload changes aim even after command quantization", "[native-probe]") {
    test::ProbeOptions options;
    options.aim = "mouse";
    const test::ProbeWorkloadFactory mouse(options);
    auto previous = mouse.journal(1)[0].steadied();
    for (u32 tick = 2; tick <= 720; ++tick) {
        auto current = mouse.journal(tick)[0].steadied();
        REQUIRE(current.valid());
        CHECK(current.aimDirection != previous.aimDirection);
        previous = current;
    }
}
}
