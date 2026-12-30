#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "TestSupport.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/InputJournal.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** The console's commands that never run in the shared game, each with words after it. */
constexpr std::array<std::string_view, 10> kLocalLines{
    "help me",   "console_permissions 1", "debug_info on", "hidehud now",  "freecam on",
    "list maps", "activate switch#0",     "unlock gate#0", "lock chest#1", "party_count 2"};

/** Today's longest console line and its seat count, held here so a change to either shows. */
constexpr usize kLongestLine = 160;
constexpr u8 kSeatCount = 4;

bool valid(std::string line, u8 seat = 0) {
    return ConsoleAction{seat, std::move(line)}.valid();
}

TEST_CASE("the shared console admits exactly its eight verbs, in any case",
          "[netplay][console-input][online-console]") {
    for (const std::string_view line :
         {"get", "goto", "unlock_tower", "suicide", "god", "notarget", "noclip", "spawn", "GOD",
          "  god", "NoClip", "Get Gold 5", "get information", "spawn grunt 2"}) {
        CAPTURE(line);
        CHECK(valid(std::string(line)));
    }
    for (const std::string_view line :
         {"", "   ", "get info", "GET INFO enemy#1", "get  info", "getinfo", "noclipx", "god\tx"}) {
        CAPTURE(line);
        CHECK_FALSE(valid(std::string(line)));
    }
    for (const std::string_view line : kLocalLines) {
        CAPTURE(line);
        CHECK_FALSE(valid(std::string(line)));
    }
    constexpr char kDelete = 127;
    CHECK_FALSE(valid(std::string("god") + kDelete));
    STATIC_REQUIRE(ConsoleAction::kMaxLine == kLongestLine);
    std::string longest = "god";
    longest.resize(kLongestLine, ' ');
    CHECK(valid(longest));
    longest.push_back(' ');
    CHECK_FALSE(valid(longest));
    STATIC_REQUIRE(InputCommand::kSeats == kSeatCount);
    for (u8 seat = 0; seat < kSeatCount; ++seat) {
        CAPTURE(seat);
        CHECK(valid("god", seat));
    }
    CHECK_FALSE(valid("god", kSeatCount));
}

TEST_CASE("an admitted line longer than the wire's is admitted but not valid",
          "[netplay][console-input][online-console]") {
    std::string longer = "god";
    longer.resize(kLongestLine + 1, ' ');
    CHECK(ConsoleAction{0, longer}.admitted());
    CHECK_FALSE(ConsoleAction{0, longer}.valid());
    // Every refusal but the length holds at any length.
    std::string localLonger = "get info";
    localLonger.resize(kLongestLine + 1, ' ');
    CHECK_FALSE(ConsoleAction{0, localLonger}.admitted());
    CHECK_FALSE(ConsoleAction{kSeatCount, longer}.admitted());
    for (const std::string_view line : {"", "   ", "get info", "god\tx", "noclipx"}) {
        CAPTURE(line);
        CHECK_FALSE(ConsoleAction{0, std::string(line)}.admitted());
    }
    for (const std::string_view line : kLocalLines) {
        CAPTURE(line);
        CHECK_FALSE(ConsoleAction{0, std::string(line)}.admitted());
    }
}

TEST_CASE("a console line's packet bytes stay as they are",
          "[netplay][console-input][online-console]") {
    InputCommand command;
    command.epoch = 3;
    command.tick = 7;
    command.grant = 9;
    command.seat = 1;
    command.console = ConsoleAction{1, "spawn grunt 2"};
    command.consoleFlight = {0.5f, -1, 0};
    const auto input = InputPacket::encode(std::array{command});
    REQUIRE(input);
    constexpr std::string_view kInput = "47444c49"                    // magic
                                        "0800"                        // version
                                        "01"                          // commands
                                        "00"                          // zero
                                        "0300000000000000"            // epoch
                                        "0700000000000000"            // tick
                                        "09000000"                    // grant
                                        "01000000"                    // seat, aim, hint, revision
                                        "000000000000000000000000"    // direction, magnitude
                                        "000000000000000000000000"    // aim
                                        "0000000000000000"            // held, pressed
                                        "408100"                      // flight
                                        "0000"                        // shop order, row
                                        "0d"                          // console length
                                        "01"                          // console seat
                                        "737061776e206772756e742032"; // "spawn grunt 2"
    CHECK(test::hexBytes(*input) == kInput);
    const auto decoded = InputPacket::decode(*input);
    REQUIRE(decoded);
    REQUIRE(decoded->size() == 1);
    CHECK(decoded->front().console == command.console);

    JournalPacket::Chunk chunk;
    chunk.epoch = 3;
    chunk.firstTick = 7;
    chunk.count = 1;
    chunk.seats = 0b0010;
    chunk.last = true;
    chunk.commands = {command};
    const auto journal = JournalPacket::encode(chunk);
    REQUIRE(journal);
    constexpr std::string_view kJournal = "47444c4a05010200"
                                          "0300000000000000070000000000000001000000"
                                          "09000000a00000003f000080bf00000000"
                                          "0d01737061776e206772756e7420320100";
    CHECK(test::hexBytes(*journal) == kJournal);
    const auto chunkBack = JournalPacket::decode(*journal);
    REQUIRE(chunkBack);
    REQUIRE(chunkBack->commands.size() == 1);
    CHECK(chunkBack->commands.front().console == command.console);
}

TEST_CASE("a line has a placement's tail by its first word and its last nine alone",
          "[netplay][console-input][placement-tail]") {
    const std::string longest = "spawn object " + std::string(32, 'O') + " " +
                                std::string(16, 'M') +
                                " at -655360000 -655360000 -655360000 3599999 by 7 256 65535";
    for (const std::string& line : std::vector<std::string>{
             "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 0 3 0",
             "spawn enemy GRU 1 6 E1 at 125000 0 -400000 900000 by 0 3 0",
             "spawn critter golem at 0 0 0 0 by 0 0 0",
             "spawn critter gargoyle LION at 0 0 0 0 by 0 0 0",
             "spawn generator SPECIAL 2 at 0 0 0 0 by 0 0 0",
             "spawn item TIN_CUP at 0 0 0 0 by 0 0 0", "spawn item AT at 0 0 0 0 by 0 0 0",
             "spawn object OLD_BELL E1 at 0 0 0 0 by 0 0 0", "spawn at 0 0 0 0 by 0 0 0",
             "SPAWN item TIN_CUP AT 0 0 0 0 By 0 0 0",
             "  spawn  item TIN_CUP  at 0 0 0  0 by 0 0 0  ",
             "spawn item TIN_CUP at 01 1.5 x -1 by 9 999 none",
             "spawn enemy GRU 1 6 at 0 0 0 0 by 0 0 0 at 0 0 0 0 by 0 0 0", longest}) {
        CAPTURE(line);
        const ConsoleAction action{0, line};
        CHECK(action.hasPlacementTail());
        CHECK(action.valid());
    }
    for (const std::string_view line :
         {"", "   ", "spawn", "god", "spawn enemy GRU 1 6 E1", "spawn tin_cup at",
          "at 0 0 0 0 by 0 0 0", "get item TIN_CUP at 0 0 0 0 by 0 0 0",
          "respawn item TIN_CUP at 0 0 0 0 by 0 0 0", "spawn item TIN_CUP at 0 0 0 0 by 0 0",
          "spawn item TIN_CUP at 0 0 0 0 by 0 0 0 0", "spawn item TIN_CUP at 0 0 0 0 by 0 0 0 E1",
          "spawn item TIN_CUP at 0 0 0 by 0 0 0 0", "spawn item TIN_CUP by 0 0 0 0 at 0 0 0",
          "spawn item TIN_CUP at 0 0 0 0 0 0 0 0", "spawn item TIN_CUP 0 0 0 0 0 by 0 0 0",
          "spawn item TIN_CUP at0 0 0 0 0 by 0 0 0", "spawn item TIN_CUP at\t0 0 0 0 by 0 0 0"}) {
        CAPTURE(line);
        CHECK_FALSE(ConsoleAction{0, std::string(line)}.hasPlacementTail());
    }
}

TEST_CASE("the wire's form still takes a line with a placement's tail",
          "[netplay][console-input][placement-tail]") {
    InputCommand command;
    command.epoch = 3;
    command.tick = 7;
    command.grant = 9;
    command.console = ConsoleAction{0, "spawn item TIN_CUP at 0 0 0 0 by 0 0 0"};
    REQUIRE(command.console->hasPlacementTail());
    const auto input = InputPacket::encode(std::array{command});
    REQUIRE(input);
    const auto decoded = InputPacket::decode(*input);
    REQUIRE(decoded);
    REQUIRE(decoded->size() == 1);
    CHECK(decoded->front().console == command.console);
}

} // namespace
