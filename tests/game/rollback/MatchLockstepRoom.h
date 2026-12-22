#pragma once

#include <array>
#include <map>
#include <memory>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"

#include "fixtures/PacketStar.h"
#include "fixtures/RecordingPacketTransport.h"
#include "game/netplay/MatchSessionRoom.h"
#include "game/rollback/InputJournal.h"
#include "game/rollback/RollbackInputs.h"
#include "game/rollback/RollbackSessionHarness.h"

namespace gdl::test::lockstep {
using namespace gdl::game;
using Phase = MatchSession::Phase;
using Admission = MatchSession::Admission;
inline constexpr PacketTransport::Connection kHost = 99;
inline constexpr test::StarLinks kStar{kHost};

using Wire = test::RecordingPacketTransport;

inline std::vector<u8> inputBytes(std::span<const InputCommand> frame) {
    const auto encoded = InputPacket::encode(frame);
    REQUIRE(encoded);
    return *encoded;
}
inline std::vector<u8> inputMessage(u8 origin, std::span<const InputCommand> frame,
                                    u64 nextTick = 1, u64 serial = 1) {
    REQUIRE_FALSE(frame.empty());
    const RollbackExchange::Message message{frame.front().epoch,          origin, nextTick, {},
                                            {frame.begin(), frame.end()}, serial};
    const auto encoded = RollbackExchange::encode(message);
    REQUIRE(encoded);
    return *encoded;
}
inline std::vector<u8> controlBytes(MatchControlKind kind, const MatchContext& context) {
    const auto encoded = MatchControlPacket::encode({kind, MatchStop::None, context, {}, 0, {}});
    REQUIRE(encoded);
    return *encoded;
}

struct Room : test::MatchSessionRoom {
    explicit Room(MatchOwners roster = {1, 2, 0, 0}, u8 delay = 0)
        : MatchSessionRoom(roster, kStar) {
        std::vector<MatchLink> links;
        for (u8 peer = 2; peer <= 4; ++peer) {
            if (present(peer)) {
                links.push_back({peer, kStar.guest(peer)});
                const std::array host{MatchLink{1, kHost}};
                REQUIRE(sessions[peer].open(peer, owners, host, delay));
            }
        }
        REQUIRE(sessions[1].open(1, owners, links, delay));
    }
    /** What a packet delivered at `now` meets: its delivery mode checked against its kind,
     * then its receiver, which takes it, finds it stale, or has already stopped. */
    auto arrival(const MatchSession::Time& now) {
        return [this, &now](u8 source, u8 target, PacketTransport::Connection sender,
                            const Packet& packet) {
            CAPTURE(source, target);
            CHECK(packet.delivery == (RollbackExchange::recognizes(packet.bytes)
                                          ? PacketTransport::Delivery::Unreliable
                                          : PacketTransport::Delivery::Reliable));
            const auto admitted = sessions[target].receive(sender, packet.bytes, now);
            REQUIRE((
                admitted == Admission::Accepted || admitted == Admission::Stale ||
                (sessions[target].phase() == Phase::Stopped && admitted == Admission::WrongPhase)));
        };
    }
    void deliver(u8 source, MatchSession::Time now = MatchSession::Clock::now()) {
        PacketStar::deliver(source, arrival(now));
    }
    /** Four passes of flush then deliver. A peer's packets arrive at the clock read once its
     * flush is done, the time deliver(peer) would take. */
    void pump() {
        MatchSession::Time now;
        PacketStar::pump(
            4,
            [this, &now](u8 peer, Wire& wire) {
                sessions[peer].flush(wire);
                now = MatchSession::Clock::now();
            },
            arrival(now));
    }
    bool loaded(u8 peer) {
        if (sessions[peer].context().transition != MatchTransition::Shop &&
            bound[peer] != sessions[peer].context().epoch) {
            if (!inputs[peer].bind(sessions[peer])) {
                return false;
            }
            bound[peer] = sessions[peer].context().epoch;
        }
        return sessions[peer].loaded();
    }
    void prepare() {
        REQUIRE(sessions[1].prepare(7));
        pump();
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(sessions[peer].phase() == Phase::Loading);
                CHECK_FALSE(inputs[peer].advance());
                CHECK_FALSE(inputs[peer].sampleReady());
            }
        }
    }
    void commit() {
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(loaded(peer));
            }
        }
        pump();
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(sessions[peer].phase() == Phase::Running);
            }
        }
    }
    void ready() {
        prepare();
        commit();
    }
    std::vector<InputCommand> commands(u8 peer, u64 tick, bool actions = true) const {
        std::vector<InputCommand> frame;
        // NOLINTNEXTLINE(bugprone-too-small-loop-variable): seats and peers number at most five
        for (u8 seat = 0; seat < static_cast<u8>(owners.size()); ++seat) {
            if (owners[seat] != peer) {
                continue;
            }
            InputCommand command;
            command.epoch = sessions[1].context().epoch;
            command.tick = tick;
            command.grant = sessions[1].context().grants[seat];
            command.seat = seat;
            if (actions) {
                command.direction = {1, 0};
                command.magnitude = 0.5f;
                command.aimDirection = Vec3{0, 0, 1};
                command.heldButtons = static_cast<u32>(CommandHeld::ThrowPotion);
                if (tick % 3 == 0) {
                    command.pressedButtons = static_cast<u32>(CommandPress::UsePotion);
                }
            }
            frame.push_back(command);
        }
        return frame;
    }
    void advanceAll(u64 tick, bool actions) {
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (!present(peer)) {
                continue;
            }
            CAPTURE(peer, tick);
            const auto frame = inputs[peer].advance();
            REQUIRE(frame);
            CHECK(frame->predictedSeats == 0);
            for (u8 source = 1; source <= 4; ++source) {
                if (!present(source)) {
                    continue;
                }
                for (const auto& expected : commands(source, tick, actions)) {
                    const auto& actual = frame->commands[expected.seat];
                    CHECK(inputBytes(std::span{&actual, 1}) == inputBytes(std::span{&expected, 1}));
                }
            }
            CHECK(inputs[peer].tick() == tick + 1);
            REQUIRE(inputs[peer].complete());
        }
    }
    void agreeTerminal(MatchSession::Time now = MatchSession::Clock::now()) {
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(inputs[peer].submitBoundaryDigest(now));
            }
        }
        PacketStar::pump(
            4, [this, now](u8 peer, Wire& wire) { sessions[peer].flush(wire, now); }, arrival(now));
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(inputs[peer].completeBoundary());
            }
        }
    }
    MatchParty party() const { return MatchSessionRoom::party("NATIVE"); }
};

inline NativeAgreement::Digest observed(u8 value = 0) {
    NativeAgreement::Digest digest{};
    digest[0] = value;
    digest.back() = static_cast<u8>(value ^ 0xa5);
    return digest;
}
inline std::vector<u8> observationReport(u64 epoch, const NativeAgreement::Digest& digest) {
    NativeAgreement sender;
    const std::array links{NativeAgreement::Link{1, kHost}};
    REQUIRE(sender.open(2, epoch, {1, 2, 0, 0}, links, MatchSession::kNativeAgreementPeriod,
                        MatchSession::Time{}));
    REQUIRE(sender.submit(MatchSession::kNativeAgreementPeriod, digest, MatchSession::Time{}) ==
            NativeAgreement::Admission::Accepted);
    Wire wire;
    REQUIRE(sender.flush(wire, MatchSession::Time{}));
    REQUIRE(wire.sent.size() == 1);
    return wire.sent.front().bytes;
}
inline void pumpAgreement(Room& room, MatchSession::Time now = {}) {
    for (u8 pass = 0; pass < 3; ++pass) {
        for (u8 source = 1; source <= 4; ++source) {
            if (!room.present(source)) {
                continue;
            }
            room.sessions[source].flush(room.wires[source], now);
            auto packets = std::move(room.wires[source].sent);
            room.wires[source].sent.clear();
            for (const auto& packet : packets) {
                CHECK(packet.delivery == (RollbackExchange::recognizes(packet.bytes)
                                              ? PacketTransport::Delivery::Unreliable
                                              : PacketTransport::Delivery::Reliable));
                const auto target = source == 1 ? static_cast<u8>(packet.connection - 100) : u8{1};
                const auto connection = source == 1 ? kHost : 100 + source;
                if (room.sessions[target].dropped(source)) {
                    continue; // that link is closed; its late traffic never arrives
                }
                const bool stopped = room.sessions[target].phase() == Phase::Stopped;
                const auto result = room.sessions[target].receive(connection, packet.bytes, now);
                CAPTURE(source, target, static_cast<u32>(result),
                        RollbackExchange::recognizes(packet.bytes),
                        NativeAgreement::recognizes(packet.bytes), packet.bytes.size());
                if (stopped) {
                    // Reliable traffic already in flight can precede the Stop
                    // echo (notably a peer's scheduled observation at timeout).
                    if (RollbackExchange::recognizes(packet.bytes)) {
                        REQUIRE(RollbackExchange::decode(packet.bytes));
                    } else if (NativeAgreement::recognizes(packet.bytes)) {
                        REQUIRE(packet.bytes.size() == NativeAgreement::kPacketBytes);
                    } else {
                        const auto control = MatchControlPacket::decode(packet.bytes);
                        REQUIRE(control);
                        CHECK(control->kind == MatchControlKind::Stop);
                    }
                    // A disconnected authenticated link is removed before its
                    // already-queued traffic can arrive. Neither refusal may
                    // revive the stopped session.
                    CHECK((result == Admission::WrongPhase || result == Admission::WrongPeer));
                } else {
                    REQUIRE((result == Admission::Accepted || result == Admission::Stale));
                }
            }
        }
    }
}
inline void executeThrough(Room& room, u64 last) {
    while (room.inputs[1].tick() <= last) {
        const auto tick = room.inputs[1].tick();
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (room.present(peer)) {
                REQUIRE(room.inputs[peer].sample(
                    room.commands(peer, room.inputs[peer].sampleTick(), false)));
            }
        }
        pumpAgreement(room);
        room.advanceAll(tick, false);
    }
}
}
