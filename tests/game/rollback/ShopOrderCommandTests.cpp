#include <array>
#include <cstddef>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "game/rollback/InputJournal.h"
#include "game/rollback/RollbackInputs.h"
#include "game/rollback/SessionInputs.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr u64 kEpoch = 9;
constexpr usize kShopOrderByte = 59; ///< the order's offset within an encoded command
constexpr usize kShopRowByte = 60;
constexpr usize kConsoleLengthByte = 61;
constexpr usize kRunShopOrderByte = 42; ///< the order's offset within a journal run
constexpr usize kRunShopRowByte = 43;

u8 kindOf(ShopOrder::Kind kind) {
    return static_cast<u8>(kind);
}

InputCommand orderCommand(ShopOrder::Kind kind, u8 row, u64 tick = 1, u8 seat = 3) {
    InputCommand command;
    command.epoch = kEpoch;
    command.tick = tick;
    command.grant = 10U + seat;
    command.seat = seat;
    command.shopOrder = kindOf(kind);
    command.shopRow = row;
    return command;
}

/** Where a command's byte lies in a packet of that one command. */
usize commandByte(usize offset) {
    return InputPacket::kHeaderBytes + offset;
}
} // namespace

TEST_CASE("shop orders name a row exactly when they buy or sell, within the wire's rows",
          "[netplay][protocol][shop-order]") {
    using Kind = ShopOrder::Kind;
    for (const Kind kind : {Kind::None, Kind::Buy, Kind::Sell, Kind::Leave}) {
        const bool trades = kind == Kind::Buy || kind == Kind::Sell;
        for (const u8 row :
             {u8{0}, u8{1}, u8{InputCommand::kShopRows - 1}, InputCommand::kShopRows, u8{255}}) {
            CAPTURE(kindOf(kind), row);
            const bool valid = trades ? row < InputCommand::kShopRows : row == 0;
            CHECK(orderCommand(kind, row).valid() == valid);
            CHECK(InputPacket::encode(std::array{orderCommand(kind, row)}).has_value() == valid);
        }
    }
    CHECK_FALSE(orderCommand(Kind{4}, 0).valid());
    CHECK_FALSE(orderCommand(Kind{255}, 0).valid());
}

TEST_CASE("shop orders travel in the two bytes after the held flight",
          "[netplay][protocol][shop-order]") {
    for (const auto& [kind, row] :
         {std::pair{ShopOrder::Kind::Buy, u8{0}}, std::pair{ShopOrder::Kind::Buy, u8{5}},
          std::pair{ShopOrder::Kind::Sell, u8{127}}, std::pair{ShopOrder::Kind::Leave, u8{0}}}) {
        CAPTURE(kindOf(kind), row);
        auto command = orderCommand(kind, row);
        command.consoleFlight = {1, 0, -1};
        const auto bytes = InputPacket::encode(std::array{command});
        REQUIRE(bytes);
        CHECK(bytes->size() == InputPacket::kHeaderBytes + InputPacket::kCommandBytes);
        CHECK((*bytes)[commandByte(kShopOrderByte - 1)] == 0x81); // the flight's last axis
        CHECK((*bytes)[commandByte(kShopOrderByte)] == kindOf(kind));
        CHECK((*bytes)[commandByte(kShopRowByte)] == row);
        CHECK((*bytes)[commandByte(kConsoleLengthByte)] == 0);
        const auto decoded = InputPacket::decode(*bytes);
        REQUIRE(decoded);
        REQUIRE(decoded->size() == 1);
        CHECK(decoded->front().shopOrder == kindOf(kind));
        CHECK(decoded->front().shopRow == row);
        CHECK(InputPacket::encode(*decoded) == bytes);
        CHECK(command.steadied().shopOrder == command.shopOrder);
        CHECK(command.steadied().shopRow == command.shopRow);
    }
    auto console = orderCommand(ShopOrder::Kind::Sell, 2);
    console.console = ConsoleAction{1, "god"};
    const auto withConsole = InputPacket::encode(std::array{console});
    REQUIRE(withConsole);
    CHECK((*withConsole)[commandByte(kShopOrderByte)] == kindOf(ShopOrder::Kind::Sell));
    CHECK((*withConsole)[commandByte(kShopRowByte)] == 2);
    CHECK((*withConsole)[commandByte(kConsoleLengthByte)] == 3);
    CHECK((*withConsole)[commandByte(kConsoleLengthByte + 1)] == 1); // the console's seat
    const auto back = InputPacket::decode(*withConsole);
    REQUIRE(back);
    CHECK(back->front().console == console.console);
    CHECK(back->front().shopRow == 2);
}

TEST_CASE("an input packet with an impossible order or of the version before orders is refused",
          "[netplay][protocol][shop-order]") {
    const auto buy = InputPacket::encode(std::array{orderCommand(ShopOrder::Kind::Buy, 7)});
    REQUIRE(buy);
    auto corrupt = *buy;
    corrupt[commandByte(kShopOrderByte)] = 4;
    CHECK_FALSE(InputPacket::decode(corrupt));
    corrupt = *buy;
    corrupt[commandByte(kShopRowByte)] = InputCommand::kShopRows;
    CHECK_FALSE(InputPacket::decode(corrupt));
    const auto leave = InputPacket::encode(std::array{orderCommand(ShopOrder::Kind::Leave, 0)});
    REQUIRE(leave);
    corrupt = *leave;
    corrupt[commandByte(kShopRowByte)] = 1;
    CHECK_FALSE(InputPacket::decode(corrupt));

    const auto plain = InputPacket::encode(std::array{orderCommand(ShopOrder::Kind::None, 0)});
    REQUIRE(plain);
    auto previous = *plain;
    previous[4] = 6;
    CHECK_FALSE(InputPacket::decode(previous));
    // The previous version's own layout: no order bytes before the console length.
    const auto orderAt =
        previous.begin() + static_cast<std::ptrdiff_t>(commandByte(kShopOrderByte));
    previous.erase(orderAt, orderAt + 2);
    CHECK_FALSE(InputPacket::decode(previous));
}

TEST_CASE("journal runs carry shop orders and split where only the order differs",
          "[netplay][protocol][journal][shop-order]") {
    JournalPacket::Chunk chunk;
    chunk.epoch = kEpoch;
    chunk.firstTick = 1;
    chunk.count = 5;
    chunk.seats = 0b1000;
    chunk.last = true;
    const std::array orders{
        std::pair{ShopOrder::Kind::None, u8{0}}, std::pair{ShopOrder::Kind::Buy, u8{4}},
        std::pair{ShopOrder::Kind::Buy, u8{5}}, std::pair{ShopOrder::Kind::Leave, u8{0}},
        std::pair{ShopOrder::Kind::None, u8{0}}};
    for (u64 tick = 1; tick <= orders.size(); ++tick) {
        const auto& [kind, row] = orders[tick - 1];
        chunk.commands.push_back(orderCommand(kind, row, tick));
    }
    REQUIRE(chunk.valid());
    const auto bytes = JournalPacket::encode(chunk);
    REQUIRE(bytes);
    CHECK(bytes->size() == JournalPacket::kHeaderBytes + orders.size() * JournalPacket::kRunBytes);
    const usize secondRun = JournalPacket::kHeaderBytes + JournalPacket::kRunBytes;
    CHECK((*bytes)[secondRun + kRunShopOrderByte] == kindOf(ShopOrder::Kind::Buy));
    CHECK((*bytes)[secondRun + kRunShopRowByte] == 4);
    const auto decoded = JournalPacket::decode(*bytes);
    REQUIRE(decoded);
    REQUIRE(decoded->commands.size() == orders.size());
    for (usize i = 0; i < orders.size(); ++i) {
        CAPTURE(i);
        CHECK(decoded->commands[i].shopOrder == kindOf(orders[i].first));
        CHECK(decoded->commands[i].shopRow == orders[i].second);
    }
    CHECK(JournalPacket::encode(*decoded) == bytes);

    auto corrupt = *bytes;
    corrupt[secondRun + kRunShopOrderByte] = 4;
    CHECK_FALSE(JournalPacket::decode(corrupt));
    auto previous = *bytes;
    previous[4] = 2;
    CHECK_FALSE(JournalPacket::decode(previous));
}

TEST_CASE("a journal's chunks cut runs at a shop order and nowhere else",
          "[netplay][journal][shop-order]") {
    EpochInputJournal journal;
    REQUIRE(journal.open(kEpoch, {0, 0, 0, 1}));
    constexpr u64 kTicks = 40;
    constexpr u64 kOrderTick = 20;
    for (u64 tick = 1; tick <= kTicks; ++tick) {
        JournalFrame frame;
        frame[3] = tick == kOrderTick ? orderCommand(ShopOrder::Kind::Sell, 9, tick)
                                      : orderCommand(ShopOrder::Kind::None, 0, tick);
        REQUIRE(journal.append(tick, frame));
    }
    const auto chunks = JournalPacket::chunks(journal, 1, kTicks, true);
    REQUIRE(chunks.size() == 1);
    const auto bytes = JournalPacket::encode(chunks.front());
    REQUIRE(bytes);
    CHECK(bytes->size() == JournalPacket::kHeaderBytes + 3 * JournalPacket::kRunBytes);
    const auto decoded = JournalPacket::decode(*bytes);
    REQUIRE(decoded);
    REQUIRE(decoded->commands.size() == kTicks);
    for (u64 tick = 1; tick <= kTicks; ++tick) {
        CAPTURE(tick);
        const auto& command = decoded->commands[tick - 1];
        CHECK(command.shopOrder == (tick == kOrderTick ? kindOf(ShopOrder::Kind::Sell) : 0));
        CHECK(command.shopRow == (tick == kOrderTick ? 9 : 0));
    }
}

TEST_CASE("rollback input never predicts a shop order and corrects one it did not foresee",
          "[netplay][rollback-inputs][shop-order]") {
    constexpr RollbackInputs::Owners kOwners{1, 2, 0, 0};
    constexpr RollbackInputs::Grants kGrants{10, 11, 0, 0};
    const auto command = [](u8 seat, u64 tick) { return orderCommand({}, 0, tick, seat); };

    // An order arriving for a tick already played on a guess is a misprediction there.
    RollbackInputs late;
    REQUIRE(late.open(2, kEpoch, kOwners, kGrants, 0));
    REQUIRE(late.sample(std::array{command(1, 1)}));
    const auto guessed = late.advance();
    REQUIRE(guessed);
    CHECK(guessed->predictedSeats == 1);
    CHECK(guessed->commands[0].shopOrder == 0);
    REQUIRE(late.submit(1, std::array{orderCommand(ShopOrder::Kind::Buy, 3, 1, 0)}) ==
            RollbackInputs::Admission::Accepted);
    CHECK(late.mismatchTick() == 1);

    // A held order is played at its tick and never carried onward.
    RollbackInputs held;
    REQUIRE(held.open(2, kEpoch, kOwners, kGrants, 0));
    const auto buy = orderCommand(ShopOrder::Kind::Buy, 3, 1, 0);
    REQUIRE(held.submit(1, std::array{buy}) == RollbackInputs::Admission::Accepted);
    REQUIRE(held.sample(std::array{command(1, 1)}));
    const auto actual = held.advance();
    REQUIRE(actual);
    CHECK(actual->predictedSeats == 0);
    CHECK(actual->commands[0].shopOrder == buy.shopOrder);
    CHECK(actual->commands[0].shopRow == buy.shopRow);
    REQUIRE(held.sample(std::array{command(1, 2)}));
    const auto predicted = held.advance();
    REQUIRE(predicted);
    CHECK(predicted->predictedSeats == 1);
    CHECK(predicted->commands[0].shopOrder == 0);
    CHECK(predicted->commands[0].shopRow == 0);
    CHECK(predicted->commands[0].valid());
    auto again = buy;
    again.tick = 2;
    REQUIRE(held.submit(1, std::array{again}) == RollbackInputs::Admission::Accepted);
    CHECK(held.mismatchTick() == 2);

    // A resend that changes only the order of a held tick contradicts it.
    auto sold = buy;
    sold.shopOrder = kindOf(ShopOrder::Kind::Sell);
    CHECK(held.submit(1, std::array{sold}) == RollbackInputs::Admission::Conflict);
    CHECK_FALSE(held.adoptActual(sold));
    CHECK(held.adoptActual(buy));
}

TEST_CASE("held input concealment drops a shop order and the admission trace keeps it",
          "[netplay][input-timeline][shop-order]") {
    const auto buy = orderCommand(ShopOrder::Kind::Buy, 6);
    const auto concealed = InputTimeline::heldOrNeutral(buy, kEpoch, 2, buy.grant, buy.seat);
    CHECK(concealed.shopOrder == 0);
    CHECK(concealed.shopRow == 0);
    CHECK(concealed.valid());

    InputTimeline timeline;
    REQUIRE(timeline.assign(0, 2));
    InputCommand leave;
    leave.epoch = timeline.epoch();
    leave.tick = timeline.tick();
    leave.grant = timeline.grant(0);
    leave.seat = 0;
    leave.shopOrder = kindOf(ShopOrder::Kind::Leave);
    REQUIRE(timeline.submit(2, leave) == InputTimeline::Admission::Accepted);
    REQUIRE(timeline.commandTrace().size() == 1);
    CHECK(timeline.commandTrace().front().command.shopOrder == leave.shopOrder);
    CHECK(timeline.advance()[0].shopOrder == leave.shopOrder);
    REQUIRE(timeline.commandTrace().front().executedTick);
    auto still = leave;
    still.tick = timeline.tick();
    still.shopOrder = 0;
    REQUIRE(timeline.submit(2, still) == InputTimeline::Admission::Accepted);
    CHECK(timeline.commandTrace().size() == 1);
}

TEST_CASE("a seat's shop order survives the session's command and play input conversions",
          "[netplay][shop-order]") {
    PlayInput input;
    input.shopOrder = {.kind = ShopOrder::Kind::Sell, .row = 12};
    const auto command = SessionInputs::command(input, kEpoch, 1, 2, 3);
    CHECK(command.shopOrder == kindOf(ShopOrder::Kind::Sell));
    CHECK(command.shopRow == 12);
    CHECK(command.valid());
    CHECK(SessionInputs::playInput(command).shopOrder == input.shopOrder);
    const auto none = SessionInputs::command({}, kEpoch, 1, 2, 3);
    CHECK(none.shopOrder == 0);
    CHECK(none.shopRow == 0);
    CHECK(SessionInputs::playInput(none).shopOrder == ShopOrder{});
}
