#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/netplay/SessionRoom.h"
#include "game/rollback/ConsoleAction.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace gdl::test::sessions;

constexpr std::array<std::string_view, 5> kTailedLines{
    "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 0 3 0",
    "spawn enemy GRU 1 6 at 0125 1.5 x -1 by 9 999 none", "SPAWN item TIN_CUP AT 0 0 0 0 By 0 0 0",
    "  spawn  object OLD_BELL E1  at 0 0 0 0  by 0 0 0  ", "spawn at 0 0 0 0 by 0 0 0"};

constexpr std::array<std::string_view, 5> kUntailedLines{
    "spawn tin_cup at", "spawn enemy GRU 1 6 at 0 0 0 0 by 0 0",
    "spawn enemy GRU 1 6 at 0 0 0 0 by 0 0 0 0", "spawn enemy GRU 1 6 by 0 0 0 0 at 0 0 0",
    "get item TIN_CUP at 0 0 0 0 by 0 0 0"};

usize consolePackets(const Wire& wire) {
    constexpr std::array<u8, 4> kMagic{'G', 'D', 'L', 'C'};
    return static_cast<usize>(std::ranges::count_if(wire.sent, [&kMagic](const auto& sent) {
        return sent.bytes.size() > kMagic.size() &&
               std::ranges::equal(kMagic, std::span(sent.bytes).first(kMagic.size()));
    }));
}

TEST_CASE("the host's own console queues no line with a placement's tail",
          "[netplay][match-session][console-input][placement-tail]") {
    Room room({1, 2, 0, 0});
    room.ready();
    auto& host = room.sessions[1];
    for (const std::string_view line : kTailedLines) {
        CAPTURE(line);
        const ConsoleAction action{0, std::string(line)};
        REQUIRE(action.valid());
        CHECK_FALSE(host.requestConsole(action));
        CHECK_FALSE(host.takeConsoleRequest());
    }
    CHECK(host.queuedControls() == 0);
    REQUIRE(host.requestConsole({0, "god"}));
    CHECK(host.takeConsoleRequest() == std::optional{ConsoleAction{0, "god"}});
}

TEST_CASE("a guest's own console sends no line with a placement's tail",
          "[netplay][match-session][console-input][placement-tail]") {
    Room room({1, 2, 0, 0});
    room.ready();
    auto& host = room.sessions[1];
    auto& guest = room.sessions[2];
    REQUIRE(host.setConsolePermissions(true));
    room.pump();
    REQUIRE(guest.consolePermissions());
    for (const std::string_view line : kTailedLines) {
        CAPTURE(line);
        CHECK_FALSE(guest.requestConsole({1, std::string(line)}));
    }
    CHECK(guest.queuedControls() == 0);
    guest.flush(room.wires[2]);
    CHECK(consolePackets(room.wires[2]) == 0);

    REQUIRE(guest.requestConsole({1, "god"}));
    guest.flush(room.wires[2]);
    CHECK(consolePackets(room.wires[2]) == 1);
    room.pump();
    CHECK(host.takeConsoleRequest() == std::optional{ConsoleAction{1, "god"}});
}

TEST_CASE("a line without a placement's tail passes a room as before, whatever its words are",
          "[netplay][match-session][console-input][placement-tail]") {
    Room room({1, 2, 0, 0});
    room.ready();
    auto& host = room.sessions[1];
    auto& guest = room.sessions[2];
    REQUIRE(host.setConsolePermissions(true));
    room.pump();
    for (const std::string_view line : kUntailedLines) {
        CAPTURE(line);
        const ConsoleAction own{0, std::string(line)};
        const ConsoleAction asked{1, std::string(line)};
        CHECK(host.requestConsole(own));
        CHECK(host.takeConsoleRequest() == std::optional{own});
        CHECK(guest.requestConsole(asked));
        room.pump();
        CHECK(host.takeConsoleRequest() == std::optional{asked});
    }
}

} // namespace
