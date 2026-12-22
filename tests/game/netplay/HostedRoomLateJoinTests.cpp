#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/netplay/HostedRoom.h"
#include "game/netplay/HostedTrio.h"
#include "game/netplay/MatchSession.h"
#include "game/netplay/NativeAgreement.h"
#include "game/netplay/OnlineSession.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::hosted::Trio;

void agreeThrough(Trio& trio, u64 tick) {
    for (u32 frame = 0; frame < 120 && (trio.hostInputs.confirmedTick() < tick ||
                                        trio.firstInputs.confirmedTick() < tick);
         ++frame) {
        trio.step();
    }
    NativeAgreement::Digest digest{};
    digest[0] = static_cast<u8>(tick);
    for (auto* session : {&trio.host, &trio.first}) {
        REQUIRE(session->match().nativeConfirmed() >= tick);
        REQUIRE(session->match().observeNative(tick, digest));
    }
    trio.pump();
    for (auto* session : {&trio.host, &trio.first}) {
        REQUIRE(session->match().nativeAgreement());
        REQUIRE(session->match().nativeAgreement()->agreedTick() == tick);
    }
}
}

TEST_CASE("A started lobby rejects a late guest without disturbing the running peers",
          "[netplay][hosted-room][late-join]") {
    Trio trio(Trio::SecondGuest::Later);
    trio.pump();
    REQUIRE(trio.host.room());
    REQUIRE(trio.host.room()->members.size() == 2);
    REQUIRE_FALSE(trio.second.connected());
    trio.startStage();
    constexpr auto kPeriod = MatchSession::kNativeAgreementPeriod;
    agreeThrough(trio, kPeriod);
    const auto context = trio.host.match().context();
    CHECK(context.owners == MatchOwners{1, 2, 0, 0});
    const auto members = trio.host.room()->members;
    const auto revision = trio.host.room()->revision;

    trio.dialSecond();
    trio.pump();
    REQUIRE(trio.second.phase() == OnlineSession::Phase::Failed);
    CHECK(trio.secondRoom.failure() == HostedRoom::Failure::Started);
    CHECK(trio.second.failureDetail() == "Game has already started");
    CHECK(trio.second.match().phase() != MatchSession::Phase::Running);
    for (auto* session : {&trio.host, &trio.first}) {
        REQUIRE(session->phase() == OnlineSession::Phase::Active);
        REQUIRE(session->room());
        CHECK(session->room()->members == members);
        CHECK(session->room()->revision == revision);
        CHECK(session->match().context() == context);
        CHECK(session->match().phase() == MatchSession::Phase::Running);
        REQUIRE(session->match().nativeAgreement());
        CHECK(session->match().nativeAgreement()->agreedTick() == kPeriod);
        CHECK_FALSE(session->match().resyncing());
        CHECK(session->match().takeDrops().empty());
    }
    agreeThrough(trio, 2 * kPeriod);
}
