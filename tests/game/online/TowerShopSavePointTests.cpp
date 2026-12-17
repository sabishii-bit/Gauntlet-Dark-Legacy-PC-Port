#include <memory>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/net/PeerTransport.h"

#include "game/characters/CharacterSave.h"
#include "game/characters/Party.h"
#include "game/netplay/MatchSession.h"
#include "game/netplay/OnlineSession.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativePair.h"
#include "game/online/TowerShopPair.h"
#include "game/party/PlayInput.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/InputJournal.h"
#include "game/scenes/PlayScene.h"
#include "game/widgets/MenuInput.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace gdl::test;

constexpr u32 kAgreementPeriod = MatchSession::kNativeAgreementPeriod;
constexpr u64 kEarlyInPeriod = 10;
constexpr u32 kJournalHeldFrames = 8;
constexpr s32 kPlantedGold = 1000;

u64 agreedTick(const OnlineSession& session) {
    const auto* agreement = session.match().nativeAgreement();
    return agreement != nullptr ? agreement->agreedTick() : 0;
}

Menus buying(u8 seat) {
    MenuInput press;
    press.select = true;
    return pressing(seat, press);
}

const CharacterSave& keptOf(OnlineParty& party, usize local = 0) {
    REQUIRE(party.localMembers().size() > local);
    return party.localMembers()[local].save;
}

void untilEarlyInPeriod(NativePair& pair, const NativeOnlinePlay& play) {
    for (u32 at = 0;
         at < kAgreementPeriod * 2 && (play.simulatedTick() % kAgreementPeriod == 0 ||
                                       play.simulatedTick() % kAgreementPeriod > kEarlyInPeriod);
         ++at) {
        frame(pair);
    }
    REQUIRE(play.simulatedTick() % kAgreementPeriod != 0);
    REQUIRE(play.simulatedTick() % kAgreementPeriod <= kEarlyInPeriod);
}

void untilAgreed(NativePair& pair, const OnlineSession& session, u64 tick) {
    for (u32 at = 0; at < kWait && agreedTick(session) < tick; ++at) {
        frame(pair);
    }
    REQUIRE(agreedTick(session) >= tick);
    frame(pair);
}

void leaveShop(NativePair& pair, NativeOnlinePlay& play, std::initializer_list<u8> seats) {
    for (const u8 seat : seats) {
        pressOut(pair, play, seat);
    }
    if (visiting(play)) {
        untilEnded(pair, play);
    }
}
} // namespace

TEST_CASE("a shop trade is kept on its machine once the room agrees its tick",
          "[native-online-play][tower-shop][native-save][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    OrderTrace orders;
    traceOrders(pair->guestWire, pair->guestSession, orders);
    pair->settle();
    endow(*pair, {kGuestSeat});
    const CharacterSave host = keptOf(pair->hostParty);
    const s32 keys = keysOf(saveOf(pair->guest, kGuestSeat));
    const s32 keptKeys = keysOf(keptOf(pair->guestParty));
    REQUIRE(pair->guest.openShop());
    restOn(pair->guest, kGuestSeat, kKeyType);
    frame(*pair, {}, buying(kGuestSeat));
    bool tradedAhead = false;
    for (u32 at = 0; at < kWait && !pair->guest.hasCompletedProgress(); ++at) {
        frame(*pair);
        if (!pair->guest.hasCompletedProgress()) {
            CHECK(keysOf(keptOf(pair->guestParty)) == keptKeys);
            tradedAhead = tradedAhead || keysOf(saveOf(pair->guest, kGuestSeat)) == keys + 1;
        }
    }
    REQUIRE(pair->guest.hasCompletedProgress());
    const auto bought = orders.ticks(kGuestSeat, ShopOrder::Kind::Buy);
    REQUIRE(bought.size() == 1);
    CHECK(agreedTick(pair->guestSession) >= bought.front());
    CHECK(tradedAhead);
    CHECK(keysOf(keptOf(pair->guestParty)) == keys + 1);
    CHECK(keptOf(pair->guestParty).gold == saveOf(pair->guest, kGuestSeat).gold);

    s32 written = -1;
    pair->guestStore.hook = [&written](std::span<PartyMember> members) {
        REQUIRE(members.size() == 1);
        CHECK(members[0].player == kGuestDevice);
        written = keysOf(members[0].save);
    };
    REQUIRE(pair->guest.saveCompletedProgress());
    CHECK(pair->guestStore.saves == 1);
    CHECK(pair->guestStore.autoSaves == 0);
    CHECK(written == keys + 1);
    CHECK(pair->guest.world()->isTower());
    CHECK_FALSE(pair->host.hasCompletedProgress());
    CHECK(keptOf(pair->hostParty).toJson() == host.toJson());
}

TEST_CASE("a machine's visit to the shop is auto-saved once, as its players' last Leave is agreed",
          "[native-online-play][tower-shop][native-save][assets]") {
    const bool autoSave = GENERATE(true, false);
    CAPTURE(autoSave);
    auto pair = std::make_unique<NativePair>(immediateTower(), "", autoSave, "L1", false, 1, true);
    OrderTrace orders;
    traceOrders(pair->hostWire, pair->hostSession, orders);
    std::vector<std::vector<s32>> written;
    pair->hostStore.hook = [&written](std::span<PartyMember> members) {
        REQUIRE(members.size() == 2);
        CHECK(members[0].player == kHostDevice);
        CHECK(members[1].player == kSecondHostDevice);
        written.push_back({keysOf(members[0].save), keysOf(members[1].save)});
    };
    pair->settle();
    endow(*pair, {kHostSeat, kSecondHostSeat});
    const s32 keys = keysOf(saveOf(pair->host, kHostSeat));
    REQUIRE(pair->host.openShop());
    restOn(pair->host, kHostSeat, kKeyType);
    restOn(pair->host, kSecondHostSeat, kKeyType);
    Menus trade{};
    trade.at(kHostSeat).select = true;
    trade.at(kSecondHostSeat).select = true;
    frame(*pair, trade);
    for (u32 at = 0; at < kWait && !pair->host.hasCompletedProgress(); ++at) {
        frame(*pair);
    }
    REQUIRE(pair->host.hasCompletedProgress());
    CHECK(visiting(pair->host));
    CHECK(pair->hostStore.autoSaves == 0);

    leaveShop(*pair, pair->host, {kHostSeat, kSecondHostSeat});
    CHECK(pair->hostStore.autoSaves == 0);
    frame(*pair);
    const auto left = orders.ticks(kHostSeat, ShopOrder::Kind::Leave);
    REQUIRE(left.size() == 1);
    REQUIRE(orders.ticks(kSecondHostSeat, ShopOrder::Kind::Leave) == left);
    untilAgreed(*pair, pair->hostSession, left.front());
    CHECK(pair->hostStore.autoSaves == (autoSave ? 1U : 0U));
    if (autoSave) {
        REQUIRE(written.size() == 1);
        CHECK(written.front() == std::vector<s32>{keys + 1, keys + 1});
    }
    for (u32 at = 0; at < kAgreementPeriod * 2; ++at) {
        frame(*pair);
    }
    CHECK(pair->hostStore.autoSaves == (autoSave ? 1U : 0U));

    REQUIRE(pair->host.openShop());
    leaveShop(*pair, pair->host, {kHostSeat, kSecondHostSeat});
    frame(*pair);
    const auto leftAgain = orders.ticks(kHostSeat, ShopOrder::Kind::Leave);
    REQUIRE(leftAgain.size() == 2);
    untilAgreed(*pair, pair->hostSession, leftAgain.back());
    CHECK(pair->hostStore.autoSaves == (autoSave ? 2U : 0U));
    CHECK(pair->guestStore.autoSaves == 0);
}

TEST_CASE("trades the room agreed are auto-saved as the game closes or fails, the rest never",
          "[native-online-play][tower-shop][native-save][assets]") {
    const bool autoSave = GENERATE(true, false);
    const bool failing = GENERATE(false, true);
    CAPTURE(autoSave, failing);
    auto pair = std::make_unique<NativePair>(immediateTower(), "", autoSave);
    std::vector<s32> written;
    pair->hostStore.hook = [&written](std::span<PartyMember> members) {
        REQUIRE(members.size() == 1);
        written.push_back(keysOf(members[0].save));
    };
    pair->settle();
    endow(*pair, {kHostSeat});
    const s32 keys = keysOf(saveOf(pair->host, kHostSeat));
    REQUIRE(pair->host.openShop());
    restOn(pair->host, kHostSeat, kKeyType);
    frame(*pair, buying(kHostSeat));
    for (u32 at = 0; at < kWait && !pair->host.hasCompletedProgress(); ++at) {
        frame(*pair);
    }
    REQUIRE(pair->host.hasCompletedProgress());
    REQUIRE(keysOf(keptOf(pair->hostParty)) == keys + 1);

    untilEarlyInPeriod(*pair, pair->host);
    frame(*pair, buying(kHostSeat));
    for (u32 at = 0; at < kWait && keysOf(saveOf(pair->host, kHostSeat)) != keys + 2; ++at) {
        frame(*pair);
    }
    REQUIRE(keysOf(saveOf(pair->host, kHostSeat)) == keys + 2);
    REQUIRE(keysOf(keptOf(pair->hostParty)) == keys + 1);
    CHECK(pair->hostStore.autoSaves == 0);

    if (failing) {
        pair->hostService.closed = true;
        REQUIRE(pair->host.update({}) == NativeOnlinePlay::Phase::Failed);
    } else {
        pair->host.close();
    }
    CHECK(pair->hostStore.autoSaves == (autoSave ? 1U : 0U));
    CHECK(written == (autoSave ? std::vector<s32>{keys + 1} : std::vector<s32>{}));
    pair->host.close();
    CHECK(pair->hostStore.autoSaves == (autoSave ? 1U : 0U));
}

TEST_CASE("a rebuilt guest keeps the host's record of its trades and saves each visit once",
          "[native-online-play][tower-shop][native-save][native-rollback-online][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", true, "L1", true);
    OrderTrace orders;
    traceOrders(pair->guestWire, pair->guestSession, orders);
    std::vector<CharacterSave> written;
    pair->guestStore.hook = [&written](std::span<PartyMember> members) {
        REQUIRE(members.size() == 1);
        written.push_back(members[0].save);
    };
    pair->settle();
    REQUIRE(pair->hostSession.match().setConsolePermissions(true));
    for (u32 at = 0; at < 10 && !pair->guestSession.match().consolePermissions(); ++at) {
        pair->step();
    }
    REQUIRE(pair->guestSession.match().requestConsole({kGuestSeat, "get gold 5000"}));
    for (u32 at = 0; at < 30; ++at) {
        pair->step();
    }
    REQUIRE(saveOf(pair->guest, kGuestSeat).gold >= kGold);
    const s32 keys = keysOf(saveOf(pair->guest, kGuestSeat));

    REQUIRE(pair->guest.openShop());
    restOn(pair->guest, kGuestSeat, kKeyType);
    frame(*pair, {}, buying(kGuestSeat));
    leaveShop(*pair, pair->guest, {kGuestSeat});
    for (u32 at = 0; at < kWait && pair->guestStore.autoSaves == 0; ++at) {
        frame(*pair);
    }
    REQUIRE(pair->guestStore.autoSaves == 1);
    REQUIRE(keysOf(written.back()) == keys + 1);
    const CharacterSave saved = keptOf(pair->guestParty);

    REQUIRE(pair->guest.openShop());
    restOn(pair->guest, kGuestSeat, kKeyType);
    untilEarlyInPeriod(*pair, pair->guest);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): a planted divergence
    const_cast<PlayerActor*>(pair->guest.scene()->actor(kGuestSeat))->save().gold += kPlantedGold;
    frame(*pair, {}, buying(kGuestSeat));
    const PlayScene* diverged = pair->guest.scene();
    bool holding = true;
    pair->hostWire.beforeSend = [&holding](std::span<const u8> bytes, auto) {
        return holding && JournalPacket::recognizes(bytes) ? PeerTransport::SendResult::Congested
                                                           : PeerTransport::SendResult::Sent;
    };
    u32 resyncing = 0;
    bool rebuilt = false;
    for (u32 at = 0; at < 600 && !rebuilt; ++at) {
        frame(*pair);
        if (pair->guest.phase() == NativeOnlinePlay::Phase::Resyncing) {
            const auto bought = orders.ticks(kGuestSeat, ShopOrder::Kind::Buy);
            REQUIRE(bought.size() == 2);
            CHECK(agreedTick(pair->guestSession) >= bought.back());
            CHECK(keptOf(pair->guestParty).toJson() == saved.toJson());
            holding = ++resyncing < kJournalHeldFrames;
        }
        rebuilt = pair->guest.scene() != diverged &&
                  pair->guest.phase() == NativeOnlinePlay::Phase::Playing;
    }
    REQUIRE(resyncing >= kJournalHeldFrames);
    REQUIRE(rebuilt);
    for (u32 at = 0; at < kAgreementPeriod * 2; ++at) {
        frame(*pair);
    }
    checkAgreed(*pair);
    CHECK(visiting(pair->guest));
    CHECK(keysOf(keptOf(pair->guestParty)) == keys + 2);
    CHECK(keptOf(pair->guestParty).gold == saveOf(pair->host, kGuestSeat).gold);
    CHECK(pair->guestStore.autoSaves == 1);

    untilEarlyInPeriod(*pair, pair->guest);
    frame(*pair, {}, buying(kGuestSeat));
    for (u32 at = 0; at < kWait && orders.ticks(kGuestSeat, ShopOrder::Kind::Buy).size() < 3;
         ++at) {
        frame(*pair);
    }
    REQUIRE(orders.ticks(kGuestSeat, ShopOrder::Kind::Buy).size() == 3);
    REQUIRE(pair->guestSession.match().requestConsole({kGuestSeat, "goto G1"}));
    for (u32 at = 0; at < kWait && pair->guest.phase() != NativeOnlinePlay::Phase::Loading; ++at) {
        CHECK(keysOf(keptOf(pair->guestParty)) == keys + 2);
        frame(*pair);
    }
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Loading);
    CHECK(keysOf(keptOf(pair->guestParty)) == keys + 3);
    CHECK(pair->guestStore.autoSaves == 2);
    CHECK(keysOf(written.back()) == keys + 3);
    for (u32 at = 0; at < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                                   pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
         ++at) {
        pair->step();
    }
    REQUIRE(pair->guest.world()->ref().name == "G1");
    CHECK(pair->guestStore.autoSaves == 2);
    CHECK(orders.ticks(kGuestSeat, ShopOrder::Kind::Leave).size() == 1);
}
