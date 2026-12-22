#pragma once

#include <array>
#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "fixtures/PacketStar.h"
#include "fixtures/RecordingPacketTransport.h"
#include "game/netplay/MatchSessionRoom.h"
#include "game/rollback/SessionInputs.h"

namespace gdl::test::sessions {
using namespace game;
using Phase = MatchSession::Phase;
using Admission = MatchSession::Admission;

inline constexpr test::StarLinks kStar{.host = 99, .guestOffset = -1};

using Wire = test::RecordingPacketTransport;

struct Room : test::MatchSessionRoom {

    std::array<u64, kSlots> completed{};
    explicit Room(MatchOwners roster = {1, 2, 3, 4}) : MatchSessionRoom(roster, kStar) {
        std::vector<MatchLink> links;
        for (u8 peer = 2; peer <= 4; ++peer) {
            if (present(peer)) {
                links.push_back({peer, kStar.guest(peer)});
                const std::array server{MatchLink{1, kStar.host}};
                REQUIRE(sessions[peer].open(peer, owners, server, 0));
            }
        }
        REQUIRE(sessions[1].open(1, owners, links, 0));
    }
    bool loaded(u8 peer) {
        auto& session = sessions[peer];
        if (session.phase() != Phase::Loading) {
            return false;
        }
        if (session.context().transition != MatchTransition::Shop &&
            bound[peer] != session.context().epoch) {
            if (!inputs[peer].bind(session)) {
                return false;
            }
            bound[peer] = session.context().epoch;
        }
        return session.loaded();
    }
    bool sample(u8 peer, const SessionInputs::Frame& local = {}) {
        return inputs[peer].sampleLocal(local);
    }
    std::optional<SessionInputs::Frame> advance(u8 peer) { return inputs[peer].advancePlay(); }
    MatchParty party() const { return MatchSessionRoom::party("TEST"); }

    auto arrival(const MatchSession::Time& now) {
        return
            [this, &now](u8, u8 target, PacketTransport::Connection sender, const Packet& packet) {
                const auto admitted = sessions[target].receive(sender, packet.bytes, now);
                REQUIRE((admitted == Admission::Accepted || admitted == Admission::Stale));

                if (const auto* pending = sessions[target].pendingNativeContext()) {
                    REQUIRE(pending->sourceTick == completed[target]);
                    REQUIRE(sessions[target].completeNativeBoundary(
                        sessions[target].context().epoch, completed[target]));
                    completed[target] = 0;
                }
            };
    }

    void pump(MatchSession::Time now = MatchSession::Clock::now()) {
        PacketStar::pump(
            5, [this, now](u8 peer, Wire& wire) { sessions[peer].flush(wire, now); }, arrival(now));
    }
    void completeOne() {
        const u64 tick = inputs[1].tick();
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(sample(peer));
            }
        }
        pump();
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(inputs[peer].advance());
                REQUIRE(inputs[peer].submitBoundaryDigest());
                completed[peer] = tick;
            }
        }
        pump();
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(inputs[peer].completeBoundary());
            }
        }
    }
    void ready(MatchTransition transition = MatchTransition::Start, u32 scene = 7,
               bool challengeWon = false) {
        const auto profiles = party();
        const bool checkpointed = transition == MatchTransition::Travel ||
                                  transition == MatchTransition::SecretEnter ||
                                  transition == MatchTransition::SecretReturn;
        if (checkpointed) {
            completeOne();
        }
        REQUIRE(sessions[1].prepare(scene, transition, checkpointed ? &profiles : nullptr, nullptr,
                                    challengeWon));
        pump();
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (present(peer)) {
                REQUIRE(sessions[peer].phase() == Phase::Loading);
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
};

}
