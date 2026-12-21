#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "expansions/shared/app/LegendsCoinRoomMemento.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct Session {
    s32 name;
    s32* closed;
    Session(s32 sessionName, s32& closings) : name(sessionName), closed(&closings) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;
    ~Session() { ++*closed; }
};

TEST_CASE("A level left for its coin room is kept as it was and comes back in place of the room",
          "[legends][coin-room][legends-travel]") {
    s32 closings = 0;
    LegendsCoinRoomMemento<Session> memento;
    auto play = std::make_unique<Session>(1, closings);
    const Session* source = play.get();
    memento.leave(play, true);
    CHECK(play == nullptr);
    CHECK(memento.holds());
    CHECK(closings == 0);
    play = std::make_unique<Session>(2, closings);
    CHECK(memento.resume(play));
    CHECK(play.get() == source);
    CHECK(play->name == 1);
    CHECK(closings == 1);
    CHECK_FALSE(memento.holds());
    CHECK_FALSE(memento.resume(play));
    CHECK(play->name == 1);
}

TEST_CASE("Any other opening and the visit's end drop a level kept for a coin room",
          "[legends][coin-room][legends-travel]") {
    s32 closings = 0;
    LegendsCoinRoomMemento<Session> memento;
    auto play = std::make_unique<Session>(1, closings);
    memento.leave(play, true);
    play = std::make_unique<Session>(2, closings);
    memento.leave(play, false);
    CHECK_FALSE(memento.holds());
    CHECK(closings == 1);
    REQUIRE(play != nullptr);
    CHECK(play->name == 2);
    memento.leave(play, true);
    CHECK(memento.holds());
    memento.drop();
    CHECK_FALSE(memento.holds());
    CHECK(closings == 2);
    play = std::make_unique<Session>(3, closings);
    CHECK_FALSE(memento.resume(play));
    CHECK(play->name == 3);
}
} // namespace
