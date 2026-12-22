#include <array>
#include <limits>
#include <span>

#include <catch2/catch_test_macros.hpp>

#include "game/online/FollowerPacket.h"
#include "game/online/TravelOpening.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct Trip {
    MatchContext context{.epoch = 7,
                         .scene = 3585,
                         .transition = MatchTransition::Travel,
                         .owners = {1, 3, 2, 3},
                         .grants = {4, 20, 6, 21},
                         .sourceEpoch = 6,
                         .sourceTick = 30};
    MatchParty profiles;
    std::array<PartyMember, 2> incumbents;
    PlayOptions options;

    Trip() {
        for (usize seat = 0; seat < profiles.size(); ++seat) {
            auto& profile = profiles[seat].emplace();
            profile.name = "PLAY";
            profile.color = static_cast<s32>(seat);
        }
        incumbents[0].player = 2;
        incumbents[0].slot = 23;
        incumbents[0].turbo = 40.5f;
        incumbents[0].resultsCheckpoint = LevelResults::Checkpoint{100, 5000, 29};
        incumbents[0].helpHeard = {0, 7, 150};
        incumbents[1].player = 0;
        incumbents[1].fallen = true;
        options.position = Vec3{2.0f, 9.0f, -6.0f};
        options.yaw = 0.75f;
        options.welcome = false;
        options.beaten = LevelBeaten{2, 3};
        options.arriving = true;
        options.arrivalWorld = 2;
        options.consoleCheats[2] = {.god = true, .noclip = true};
        options.consoleCheats[1] = {.noTarget = true};
    }

    auto encode() const {
        return TravelOpening::encode(context.epoch, context.scene, incumbents, options, 7.25f);
    }
    auto decode(std::span<const u8> bytes) const {
        return TravelOpening::decode(bytes, context, 3, LevelRef::tower(), profiles);
    }
};

TEST_CASE("Legends travel preserves the pre-stage ceremony inventory only for its own tower",
          "[expansion-online][travel-opening]") {
    Trip trip;
    const auto source = ExpansionStages::resolve("mount1", {}, 3);
    const auto tower = ExpansionStages::resolve("tower2", {}, 3);
    const auto other = ExpansionStages::resolve("levelt1", {}, 3);
    REQUIRE(source);
    REQUIRE(tower);
    REQUIRE(other);
    trip.context.scene = ExpansionStages::sceneId(*tower).value();
    const ExpansionStages::Arrival visit{ExpansionStages::sceneId(*source).value(), 7, 5, 2};
    auto bytes = TravelOpening::encode(trip.context.epoch, trip.context.scene, trip.incumbents,
                                       trip.options, 7.25f, visit);
    REQUIRE(bytes);
    const auto opened = TravelOpening::decode(*bytes, trip.context, 3, *tower, trip.profiles);
    REQUIRE(opened);
    CHECK(opened->arrival == visit);
    CHECK_FALSE(TravelOpening::decode(*bytes, trip.context, 3, *other, trip.profiles));
    CHECK_FALSE(TravelOpening::encode(trip.context.epoch, ExpansionStages::sceneId(*other).value(),
                                      trip.incumbents, trip.options, 7.25f, visit));
    bytes->pop_back();
    CHECK_FALSE(TravelOpening::decode(*bytes, trip.context, 3, *tower, trip.profiles));
}

TEST_CASE("Travel transfers only transient fields and appends new seats in seat order",
          "[native-online-play][travel-opening]") {
    Trip trip;
    const auto bytes = trip.encode();
    REQUIRE(bytes);
    trip.incumbents[0].slot = 24;
    trip.incumbents[0].save.gold = 9999;
    CHECK(trip.encode() == bytes);
    const auto opened = trip.decode(*bytes);
    REQUIRE(opened);
    CHECK(opened->stage.isTower());
    CHECK(opened->stopTimeTotal == 7.25f);
    CHECK(opened->options.position == trip.options.position);
    CHECK(opened->options.yaw == trip.options.yaw);
    CHECK(opened->options.arrivalWorld == 2);
    CHECK(opened->options.arriving);
    CHECK(opened->options.welcome == false);
    CHECK(opened->options.beaten == trip.options.beaten);
    CHECK(opened->options.consoleCheats[2] == trip.options.consoleCheats[2]);
    CHECK(opened->options.consoleCheats[1] == ConsoleCheats{});
    const auto& members = opened->members;
    REQUIRE(members.size() == 4);
    CHECK(members[0].player == 2);
    CHECK(members[1].player == 0);
    CHECK(members[2].player == 1);
    CHECK(members[3].player == 3);
    CHECK(members[0].turbo == trip.incumbents[0].turbo);
    CHECK(members[0].resultsCheckpoint == trip.incumbents[0].resultsCheckpoint);
    CHECK(members[0].helpHeard == trip.incumbents[0].helpHeard);
    CHECK(members[1].fallen);
    CHECK_FALSE(members[2].fallen);
    CHECK_FALSE(members[2].resultsCheckpoint);
    CHECK(members[2].helpHeard.empty());
    for (const auto& member : members) {
        CHECK(member.save.color == member.player);
        CHECK_FALSE(member.slot);
    }
}

TEST_CASE("Travel rejects stale or malformed openings before any scene is loaded",
          "[native-online-play][travel-opening]") {
    Trip trip;
    const auto bytes = trip.encode();
    REQUIRE(bytes);
    for (usize length = 0; length < bytes->size(); ++length) {
        CHECK_FALSE(trip.decode(std::span{*bytes}.first(length)));
    }
    auto bad = *bytes;
    bad.push_back(0);
    CHECK_FALSE(trip.decode(bad));
    bad.resize(TravelOpening::kMaxBytes + 1);
    CHECK_FALSE(trip.decode(bad));
    ++trip.context.epoch;
    ++trip.context.sourceEpoch;
    CHECK_FALSE(trip.decode(*bytes));
    --trip.context.epoch;
    --trip.context.sourceEpoch;
    ++trip.context.scene;
    CHECK_FALSE(trip.decode(*bytes));
    --trip.context.scene;
    CHECK_FALSE(TravelOpening::decode(*bytes, trip.context, 2, LevelRef::tower(), trip.profiles));
    trip.profiles[3].reset();
    CHECK_FALSE(trip.decode(*bytes));
}

TEST_CASE("Travel rejects noncanonical transient histories and impossible meter values",
          "[native-online-play][travel-opening]") {
    Trip trip;
    SECTION("duplicate seat") {
        trip.incumbents[1].player = 2;
    }
    SECTION("negative seat") {
        trip.incumbents[1].player = -1;
    }
    SECTION("help order") {
        trip.incumbents[1].helpHeard = {2, 1};
    }
    SECTION("duplicate help") {
        trip.incumbents[1].helpHeard = {2, 2};
    }
    SECTION("unknown help") {
        trip.incumbents[1].helpHeard = {151};
    }
    SECTION("overspent meter") {
        trip.incumbents[1].turbo = -2.0f;
    }
    SECTION("infinite yaw") {
        trip.options.yaw = std::numeric_limits<f32>::infinity();
    }
    SECTION("bad checkpoint") {
        trip.incumbents[0].resultsCheckpoint->kills = -1;
    }
    SECTION("initial load only") {
        trip.options.items.push_back({"APPLE", {}});
    }
    CHECK_FALSE(trip.encode());
}

TEST_CASE("Follower stream preserves four changing inputs per tick across packet boundaries",
          "[native-follower][journal]") {
    const Trip trip;
    EpochInputJournal history;
    EpochInputJournal copy;
    REQUIRE(history.open(trip.context.epoch, trip.context.owners));
    REQUIRE(copy.open(trip.context.epoch, trip.context.owners));
    constexpr u64 kEnd = MatchSession::kNativeAgreementPeriod;
    for (u64 tick = 1; tick <= kEnd; ++tick) {
        JournalFrame row{};
        for (usize seat = 0; seat < row.size(); ++seat) {
            auto& cmd = row[seat];
            cmd.epoch = trip.context.epoch;
            cmd.seat = static_cast<u8>(seat);
            cmd.grant = trip.context.grants[seat];
            cmd.tick = tick;
            cmd.direction = {(tick + seat) % 2 != 0 ? -1.0f : 1.0f, 0.0f};
            cmd.magnitude = 1.0f;
        }
        REQUIRE(history.append(tick, row));
    }
    std::deque<FollowerPacket::Bytes> packets;
    REQUIRE(FollowerPacket::frames(packets, history, 1, kEnd));
    REQUIRE(packets.size() > 1);
    for (const auto& bytes : packets) {
        CHECK(bytes.size() + 4 <= PacketTransport::kMaxPacketBytes);
        const auto chunk = FollowerPacket::decode(bytes);
        REQUIRE(chunk);
        CHECK(chunk->tick == copy.through() + 1);
        CHECK(chunk->kind == FollowerPacket::Kind::Frames);
        REQUIRE(FollowerPacket::append(copy, chunk->body));
        CHECK_FALSE(FollowerPacket::append(copy, chunk->body));
    }
    REQUIRE(copy.through() == kEnd);
    for (u64 tick = 1; tick <= kEnd; ++tick) {
        const auto actual = copy.frame(tick);
        const auto expected = history.frame(tick);
        REQUIRE(actual);
        REQUIRE(expected);
        for (usize seat = 0; seat < actual->size(); ++seat) {
            CHECK(actual->at(seat).direction.x == expected->at(seat).direction.x);
            CHECK(actual->at(seat).grant == expected->at(seat).grant);
        }
    }
}

TEST_CASE("Join opening fragments reject truncated and oversized compressed payloads",
          "[native-follower]") {
    FollowerPacket message{FollowerPacket::Kind::Opening, 1, 0,
                           FollowerPacket::Bytes(FollowerPacket::kFragment, 23)};
    auto bytes = message.encode();
    REQUIRE(bytes.size() < message.body.size());
    const auto decoded = FollowerPacket::decode(bytes);
    REQUIRE(decoded);
    CHECK(decoded->body == message.body);
    bytes.pop_back();
    CHECK_FALSE(FollowerPacket::decode(bytes));
    bytes.resize(PacketTransport::kMaxPacketBytes);
    CHECK_FALSE(FollowerPacket::decode(bytes));
    message.body = bytes;
    CHECK(message.encode().empty());
}
}
