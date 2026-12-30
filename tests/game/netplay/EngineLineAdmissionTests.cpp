#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/MatchLockstepRoom.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace gdl::test::lockstep;

constexpr u8 kHostSeat = 0;
constexpr u8 kGuestSeat = 1;
constexpr std::string_view kSoundLine = "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 0 3 0";
constexpr std::string_view kBrokenLine = "spawn enemy GRU 1 6 at 0125 1.5 x -1 by 9 999 none";

std::unique_ptr<Room> openRoom() {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 0, 0});
    room->ready();
    REQUIRE(room->sessions[1].setConsolePermissions(true));
    room->pump();
    REQUIRE(room->sessions[2].consolePermissions());
    return room;
}

bool isConsoleRequest(const Room::Packet& packet) {
    constexpr std::array<u8, 6> kHead{'G', 'D', 'L', 'C', 1, 1};
    return packet.bytes.size() > kHead.size() &&
           std::ranges::equal(kHead, std::span(packet.bytes).first(kHead.size()));
}

std::vector<u8> takeRequest(Room& room, std::string_view line) {
    REQUIRE(room.sessions[2].requestConsole({kGuestSeat, std::string(line)}));
    room.sessions[2].flush(room.wires[2]);
    auto& sent = room.wires[2].sent;
    const auto packet = std::ranges::find_if(sent, isConsoleRequest);
    REQUIRE(packet != sent.end());
    const std::vector<u8> bytes = packet->bytes;
    sent.clear();
    return bytes;
}

std::vector<u8> withLine(const std::vector<u8>& request, std::string_view line) {
    constexpr std::ptrdiff_t kLengthByte = 36;
    std::vector<u8> forged(request.begin(), request.begin() + kLengthByte);
    forged.push_back(static_cast<u8>(line.size()));
    forged.insert(forged.end(), line.begin(), line.end());
    return forged;
}

struct CarriedLine {
    u8 peer = 0;
    u64 tick = 0;
    std::string line;
    bool operator==(const CarriedLine&) const = default;
};

std::vector<CarriedLine> playTick(Room& room, u64 tick) {
    for (u8 peer = 1; peer <= 2; ++peer) {
        auto frame = room.commands(peer, tick, false);
        if (peer == 1) {
            frame.front().console = room.sessions[1].takeConsoleRequest();
        }
        REQUIRE(room.inputs[peer].sample(frame));
    }
    room.pump();
    std::vector<CarriedLine> carried;
    for (u8 peer = 1; peer <= 2; ++peer) {
        const auto frame = room.inputs[peer].advance();
        REQUIRE(frame);
        REQUIRE(frame->predictedSeats == 0);
        for (const InputCommand& command : frame->commands) {
            if (command.console) {
                carried.push_back({peer, tick, command.console->line});
            }
        }
        REQUIRE(room.inputs[peer].complete());
    }
    return carried;
}

TEST_CASE("a guest's packet with a placement's tail is stale, and the guest stays in the room",
          "[match-lockstep][console-input][placement-tail]") {
    const std::string_view line = GENERATE(kSoundLine, kBrokenLine);
    CAPTURE(line);
    const auto room = openRoom();
    auto& host = room->sessions[1];
    const auto request = takeRequest(*room, "god");
    REQUIRE(withLine(request, "god") == request);

    CHECK(host.receive(kStar.guest(2), withLine(request, line)) == Admission::Stale);
    CHECK_FALSE(host.takeConsoleRequest());
    CHECK(host.phase() == Phase::Running);
    CHECK_FALSE(host.dropped(2));
    CHECK(host.queuedControls() == 0);

    CHECK(host.receive(kStar.guest(2), request) == Admission::Accepted);
    CHECK(host.takeConsoleRequest() == std::optional{ConsoleAction{kGuestSeat, "god"}});
    CHECK(playTick(*room, 1).empty());
}

TEST_CASE("the ticks of a room never carry a line with a placement's tail from either side",
          "[match-lockstep][console-input][placement-tail]") {
    constexpr u64 kOfferedTicks = 6;
    const auto room = openRoom();
    auto& host = room->sessions[1];
    auto& guest = room->sessions[2];
    const auto request = takeRequest(*room, "notarget");
    for (u64 tick = 1; tick <= kOfferedTicks; ++tick) {
        CAPTURE(tick);
        const std::string line(tick % 2 == 0 ? kSoundLine : kBrokenLine);
        CHECK_FALSE(host.requestConsole({kHostSeat, line}));
        CHECK_FALSE(guest.requestConsole({kGuestSeat, line}));
        CHECK(host.receive(kStar.guest(2), withLine(request, line)) == Admission::Stale);
        CHECK(playTick(*room, tick).empty());
    }

    REQUIRE(host.requestConsole({kHostSeat, "god"}));
    REQUIRE(host.receive(kStar.guest(2), request) == Admission::Accepted);
    constexpr u64 kHostLineTick = kOfferedTicks + 1;
    constexpr u64 kGuestLineTick = kOfferedTicks + 2;
    CHECK(playTick(*room, kHostLineTick) ==
          std::vector<CarriedLine>{{1, kHostLineTick, "god"}, {2, kHostLineTick, "god"}});
    CHECK(
        playTick(*room, kGuestLineTick) ==
        std::vector<CarriedLine>{{1, kGuestLineTick, "notarget"}, {2, kGuestLineTick, "notarget"}});
}

} // namespace
