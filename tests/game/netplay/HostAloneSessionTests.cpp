#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"

#include "fixtures/RecordingPacketTransport.h"
#include "game/characters/CharacterProfile.h"
#include "game/config/GameConfig.h"
#include "game/netplay/HostedRoom.h"
#include "game/netplay/MatchSession.h"
#include "game/netplay/NativeAgreement.h"
#include "game/netplay/OnlineSession.h"
#include "game/online/AgreedSetup.h"
#include "game/rollback/RollbackSessionHarness.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct SoloHost {
    test::RecordingPacketTransport wire;
    HostedRoom room;
    OnlineSession host;
    test::RollbackSessionHarness inputs;
    MatchSession::Time now = MatchSession::Clock::now();

    explicit SoloHost(u8 players = 1, u8 delay = 0)
        : room(wire, true, players, "test", std::string(64, 'a')),
          host(room, room.transport(), true, players) {
        const OnlineSession::NativeIdentity identity{"test", "test-runtime", std::string(64, 'a'),
                                                     std::string(64, 'b'), "en"};
        REQUIRE(host.configureNative(
            identity, OnlineSession::NativeRules{.scene = 1, .startupDelay = delay}));
        std::vector<CharacterProfile> selections(players);
        for (usize seat = 0; seat < selections.size(); ++seat) {
            selections[seat].name = std::string(1, static_cast<char>('A' + seat));
            selections[seat].character = static_cast<s32>(seat);
        }
        REQUIRE(host.select(selections));
        host.update(0);
        REQUIRE(host.ready());
        host.update(0);
        REQUIRE(host.start());
        for (u32 attempt = 0; attempt < 10 && !host.nativeSetupPending(); ++attempt) {
            host.update(0);
        }
        REQUIRE(host.nativeSetupPending());
        test::confirmAgreedSetup(host, GameConfig{}, {});
        host.update(0);
        REQUIRE(host.phase() == OnlineSession::Phase::Active);
        REQUIRE(host.memberLinks().empty());
        REQUIRE(host.match().prepare(1));
        MatchOwners owners{};
        std::fill_n(owners.begin(), players, u8{1});
        CHECK(host.match().context().owners == owners);
        CHECK(host.match().context().inputLead == delay);
        load();
    }

    void load() {
        auto& match = host.match();
        REQUIRE(match.phase() == MatchSession::Phase::Loading);
        REQUIRE(inputs.bind(match));
        REQUIRE(match.loaded());
        REQUIRE(match.phase() == MatchSession::Phase::Running);
    }

    void play(u64 count) {
        auto& match = host.match();
        const auto end = inputs.tick() + count;
        for (u64 tick = inputs.tick(); tick < end; ++tick) {
            CAPTURE(tick);
            REQUIRE(inputs.sampleLocal({}));
            REQUIRE(inputs.advance());
            REQUIRE(inputs.complete());
            if (tick % MatchSession::kNativeAgreementPeriod == 0) {
                NativeAgreement::Digest digest{};
                digest[0] = static_cast<u8>(tick);
                REQUIRE(match.observeNative(tick, digest, now));
            }
            now += std::chrono::milliseconds{17};
            match.update(1.0 / 60, now);
            match.flush(room.transport(), now);
        }
        CHECK(match.phase() == MatchSession::Phase::Running);
        CHECK(inputs.confirmedTick() == end - 1);
        CHECK(match.nativeConfirmed() == end - 1);
        REQUIRE(match.nativeAgreement() != nullptr);
        CHECK(match.nativeAgreement()->agreedTick() == end - 1);
        CHECK(wire.attempts == 0);
    }
};
}

TEST_CASE("A lone host starts and confirms every seat without a network link",
          "[netplay][host-alone]") {
    const auto players = GENERATE(as<u8>{}, 1, 2, 3, 4);
    const auto delay = GENERATE(as<u8>{}, 0, 1, 2, 3, 4);
    CAPTURE(players, delay);
    SoloHost solo(players, delay);
    solo.play(600);
}

TEST_CASE("A lone host agrees a travel boundary and continues with the same party",
          "[netplay][host-alone]") {
    SoloHost solo(3, 2);
    solo.play(60);
    auto& match = solo.host.match();
    const auto before = match.context();
    REQUIRE(solo.inputs.submitBoundaryDigest(solo.now));
    REQUIRE(solo.inputs.completeBoundary());
    REQUIRE(solo.host.party());
    REQUIRE(match.prepare(2, MatchTransition::Travel, solo.host.party()));
    REQUIRE(match.travelParty());
    CHECK(match.context().epoch == before.epoch + 1);
    CHECK(match.context().sourceEpoch == before.epoch);
    CHECK(match.context().sourceTick == 60);
    CHECK(match.context().owners == before.owners);
    solo.load();
    solo.play(120);
}

TEST_CASE("A host with no peers owes nobody a heartbeat or a load acknowledgement",
          "[netplay][host-alone]") {
    SoloHost solo;
    solo.play(30);
    auto& match = solo.host.match();
    constexpr auto kElapsed =
        std::chrono::seconds{static_cast<s64>(MatchSession::kGuestLoadTimeout)} +
        NativeAgreement::kGuestTimeout;
    solo.now += kElapsed;
    match.update(static_cast<f64>(kElapsed.count()), solo.now);
    REQUIRE(match.phase() == MatchSession::Phase::Running);
    CHECK(match.quietPeers(MatchSession::kQuietAfter, solo.now).empty());
    CHECK(match.quietSeconds(solo.now) == 0);
    CHECK(match.takeDrops().empty());
    solo.play(60);
}

TEST_CASE("A lone host closes the room without waiting for a peer", "[netplay][host-alone]") {
    SoloHost solo;
    solo.play(30);
    solo.host.leave();
    solo.host.update(0);
    CHECK(solo.host.phase() == OnlineSession::Phase::Closed);
    CHECK(solo.host.match().stopReason() == MatchStop::Left);
    CHECK(solo.wire.attempts == 0);
}
