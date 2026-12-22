#include <array>

#include <catch2/catch_test_macros.hpp>

#include "game/rollback/RollbackInputs.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr RollbackInputs::Owners kOwners{0, 1, 0, 3};
constexpr RollbackInputs::Grants kGrants{0, 7, 0, 12};

InputCommand recorded(u8 seat, u64 tick) {
    InputCommand command;
    command.epoch = 8;
    command.tick = tick;
    command.grant = kGrants[seat];
    command.seat = seat;
    return command;
}

TEST_CASE("The unseated follower can only consume confirmed journal commands",
          "[rollback][native-follower]") {
    RollbackInputs inputs;
    CHECK_FALSE(inputs.open(0, 8, kOwners, kGrants));
    CHECK_FALSE(inputs.openFollower(0, kOwners, kGrants));
    CHECK_FALSE(inputs.openFollower(8, {0, 2, 0, 3}, kGrants));
    CHECK_FALSE(inputs.openFollower(8, kOwners, {0, 7, 0, 0}));
    REQUIRE(inputs.openFollower(8, kOwners, kGrants));
    const std::array host{recorded(1, 1)};
    CHECK_FALSE(inputs.sampleReady());
    CHECK(inputs.sampleTick() == 0);
    CHECK_FALSE(inputs.sample(host));
    CHECK(inputs.submit(1, host) == RollbackInputs::Admission::WrongPeer);
    CHECK_FALSE(inputs.observeHostReceipt(3, 1));
    CHECK(inputs.observePeerTick(1, 8, 1) == RollbackInputs::Admission::WrongPeer);
    CHECK_FALSE(inputs.resumeSampling());
    CHECK_FALSE(inputs.suspend(1, 1));
    CHECK_FALSE(inputs.adoptActual(recorded(3, 2)));
    auto impostor = recorded(3, 1);
    ++impostor.grant;
    CHECK_FALSE(inputs.adoptActual(impostor));
    auto unauthorized = recorded(3, 1);
    unauthorized.console = ConsoleAction{1, "get key 2"};
    CHECK_FALSE(inputs.adoptActual(unauthorized));
    unauthorized.console.reset();
    unauthorized.pressedButtons = static_cast<u32>(CommandPress::Regroup);
    CHECK_FALSE(inputs.adoptActual(unauthorized));
    for (u64 tick = 1; tick <= 256; ++tick) {
        auto guest = recorded(3, tick);
        guest.heldButtons = static_cast<u32>(CommandHeld::Attack);
        REQUIRE(inputs.adoptActual(guest));
        REQUIRE_FALSE(inputs.advance());
        REQUIRE(inputs.adoptActual(recorded(1, tick)));
        REQUIRE(inputs.ready());
        auto frame = inputs.advance();
        REQUIRE(frame);
        CHECK(frame->predictedSeats == 0);
        CHECK(frame->commands[3].held(CommandHeld::Attack));
        CHECK(inputs.confirmedTick() == tick);
        REQUIRE_FALSE(inputs.adoptActual(guest));
        REQUIRE_FALSE(inputs.ready());
    }
    CHECK_FALSE(inputs.timeSyncIdle());
    CHECK_FALSE(inputs.mismatchTick());
    CHECK_FALSE(inputs.replaying());
    CHECK(inputs.actualAfter(0).empty());
    CHECK(inputs.redundantInputs().empty());
    CHECK(inputs.resendInputs(1).empty());
}

TEST_CASE("A journaled drop culls only at its recorded tick", "[rollback][native-follower]") {
    RollbackInputs inputs;
    REQUIRE(inputs.openFollower(8, kOwners, kGrants));
    REQUIRE(inputs.adoptActual(recorded(1, 1)));
    REQUIRE(inputs.adoptActual(recorded(3, 1)));
    REQUIRE(inputs.advance());
    REQUIRE_FALSE(inputs.suspend(3, 1));
    REQUIRE(inputs.suspend(3, 2));
    REQUIRE(inputs.suspend(3, 2));
    REQUIRE_FALSE(inputs.suspend(3, 3));
    CHECK_FALSE(inputs.suspendedSeat(3, 1));
    CHECK(inputs.suspendedSeat(3, 2));
    auto move = recorded(3, 2);
    move.heldButtons = static_cast<u32>(CommandHeld::Attack);
    CHECK_FALSE(inputs.adoptActual(move));
    REQUIRE(inputs.adoptActual(recorded(3, 2)));
    REQUIRE_FALSE(inputs.advance());
    REQUIRE(inputs.adoptActual(recorded(1, 2)));
    const auto frame = inputs.advance();
    REQUIRE(frame);
    CHECK(frame->predictedSeats == 0);
    CHECK(frame->commands[3].tick == 2);
    CHECK(frame->commands[3].heldButtons == 0);
    CHECK(inputs.confirmedTick() == 2);
}
}
