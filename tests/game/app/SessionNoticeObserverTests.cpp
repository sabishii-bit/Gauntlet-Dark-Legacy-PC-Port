#include <chrono>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"

#include "TestSupport.h"
#include "game/app/SessionNoticeObserver.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace std::chrono_literals;

TEST_CASE("Departures retain each display name and count only visible seconds", "[drop][notices]") {
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    MatchParty party;
    party[1].emplace().name = "P_ONE";
    party[3].emplace().name = "P_TWO";
    SessionNoticeObserver notices;
    notices.observe({1, 2, 0, 2}, party, strings);
    const SessionNoticeObserver::Clock::time_point start{};
    CHECK_FALSE(notices.advance(start, true));
    notices.observe({1, 0, 0, 0}, {}, strings);
    notices.observe({1, 0, 0, 0}, {}, strings);
    CHECK_FALSE(notices.advance(start + 1s, false));
    const auto message = [&](auto time) {
        const auto* line = notices.advance(start + time, true);
        REQUIRE(line);
        return *line;
    };
    CHECK(message(10s) == "P ONE has disconnected from the session.");
    CHECK_FALSE(notices.advance(start + 12s, false));
    CHECK(message(30s) == "P ONE has disconnected from the session.");
    CHECK(message(33s) == "P TWO has disconnected from the session.");
    CHECK_FALSE(notices.advance(start + 38s, true));
}

TEST_CASE("A seat replacement announces both names once", "[online-join][notices]") {
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    MatchParty party;
    party[1].emplace().name = "OLD";
    SessionNoticeObserver notices;
    notices.observe({1, 2, 0, 0}, party, strings);
    party[1]->name = "NEW";
    notices.observe({1, 3, 0, 0}, party, strings);
    notices.observe({1, 3, 0, 0}, party, strings);
    const SessionNoticeObserver::Clock::time_point start{};
    REQUIRE(notices.advance(start, true));
    CHECK(*notices.advance(start, true) == "OLD has disconnected from the session.");
    REQUIRE(notices.advance(start + 5s, true));
    CHECK(*notices.advance(start + 5s, true) == "NEW has joined the session.");
    CHECK_FALSE(notices.advance(start + 10s, true));
}

TEST_CASE("The session bar keeps the first eight messages in order", "[drop][notices]") {
    SessionNoticeObserver notices;
    for (int i = 0; i < 10; ++i) {
        notices.push(std::to_string(i));
    }
    SessionNoticeObserver::Clock::time_point now{};
    for (int i = 0; i < 8; ++i) {
        const auto* line = notices.advance(now, true);
        REQUIRE(line);
        CHECK(*line == std::to_string(i));
        now += 5s;
    }
    CHECK_FALSE(notices.advance(now, true));
}
}
