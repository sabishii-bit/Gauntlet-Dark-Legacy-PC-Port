#pragma once

#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/CanonicalDigestSink.h"

#include "game/netplay/OnlinePair.h"
#include "game/netplay/RollbackExchange.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativePair.h"
#include "game/online/TowerShopVisits.h"
#include "game/party/PlayInput.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/InputCommand.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/PlayScene.h"
#include "game/shop/ShopSession.h"
#include "game/widgets/MenuInput.h"

namespace gdl::test {
using Menus = TowerShopVisits::Inputs;

inline constexpr f64 kFrame = 1.0 / 60.0;
inline constexpr f64 kSettle = 4.0; ///< long enough for a lane's list to come to rest on its row
inline constexpr s32 kGold = 5000;
inline constexpr s32 kKeyType = 1; ///< a key's row in the shop's catalog
inline constexpr u32 kWait = 900;  ///< frames any wait below may take
inline constexpr u8 kHostSeat = kSeats[0];
inline constexpr u8 kGuestSeat = kSeats[1];
inline constexpr u32 kHostDevices = (1U << kHostDevice) | (1U << kSecondHostDevice);

/** The shop orders a machine's commands carried on the wire, by seat and tick. */
struct OrderTrace {
    std::array<std::map<u64, ShopOrder>, InputCommand::kSeats> seats;

    void observe(std::span<const u8> bytes, u8 origin) {
        if (!RollbackExchange::recognizes(bytes)) {
            return;
        }
        const auto message = RollbackExchange::decode(bytes);
        REQUIRE(message);
        if (message->origin != origin) {
            return;
        }
        for (const InputCommand& command : message->commands) {
            if (command.shopOrder != 0) {
                seats.at(command.seat)[command.tick] = {
                    .kind = static_cast<ShopOrder::Kind>(command.shopOrder),
                    .row = command.shopRow};
            }
        }
    }
    std::vector<u64> ticks(u8 seat, ShopOrder::Kind kind) const {
        std::vector<u64> found;
        for (const auto& [tick, order] : seats.at(seat)) {
            if (order.kind == kind) {
                found.push_back(tick);
            }
        }
        return found;
    }
};

inline void traceOrders(test::OnlinePair::Wire& wire, const OnlineSession& session,
                        OrderTrace& trace) {
    wire.beforeSend = [&session, &trace](std::span<const u8> bytes, auto) {
        trace.observe(bytes, session.match().localPeer());
        return PeerTransport::SendResult::Sent;
    };
}

inline bool visiting(const NativeOnlinePlay& play) {
    return play.towerShopScene() != nullptr && play.towerShopScene()->visiting();
}

/** One application frame: each machine's shop visit reads its lanes' presses, then both machines
 * play it. The devices a visit handed back as it ended in this frame's shop update, read before
 * the frame plays; none while the visits go on. */
inline std::optional<u32> frame(NativePair& pair, const Menus& host = {}, const Menus& guest = {},
                                const SessionInputs::Frame& hostDevices = {},
                                const SessionInputs::Frame& guestDevices = {}) {
    std::optional<u32> handedBack;
    for (const auto& [play, menus] :
         {std::pair{&pair.host, &host}, std::pair{&pair.guest, &guest}}) {
        const bool was = visiting(*play);
        play->updateShops(kFrame, *menus);
        if (was && !visiting(*play)) {
            handedBack = play->releasingDevices();
        }
    }
    pair.step(hostDevices, guestDevices);
    return handedBack;
}

inline Menus pressing(u8 seat, const MenuInput& input) {
    Menus menus{};
    menus.at(seat) = input;
    return menus;
}

inline AfterLevelScene& screenOf(const NativeOnlinePlay& play) {
    REQUIRE(play.towerShopScene() != nullptr);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): the test rests a lane's cursor
    return *const_cast<AfterLevelScene*>(play.towerShopScene());
}

inline const ShopLane& laneOf(const NativeOnlinePlay& play, u8 seat) {
    REQUIRE(play.towerShopScene() != nullptr);
    const auto& lanes = play.towerShopScene()->session().lanes();
    const auto found = std::ranges::find(lanes, static_cast<s32>(seat),
                                         [](const ShopLane& lane) { return lane.member.player; });
    REQUIRE(found != lanes.end());
    return *found;
}

inline const CharacterSave& saveOf(const NativeOnlinePlay& play, u8 seat) {
    REQUIRE(play.scene() != nullptr);
    REQUIRE(play.scene()->actor(seat) != nullptr);
    return play.scene()->actor(seat)->save();
}

inline s32 keysOf(const CharacterSave& save) {
    return save.progress().inventory.keys;
}

inline usize rowOf(const NativeOnlinePlay& play, s32 type) {
    const auto& items = play.scene()->towerShop()->items();
    const auto found = std::ranges::find(items, type, &ShopItem::type);
    REQUIRE(found != items.end());
    return static_cast<usize>(found - items.begin());
}

/** Rests `seat`'s cursor on the row of `type` in `play`'s shop. */
inline void restOn(NativeOnlinePlay& play, u8 seat, s32 type) {
    REQUIRE(screenOf(play).focusOnline(seat, rowOf(play, type)));
    play.updateShops(kSettle, {});
}

/** Gives `seats` gold and a key on both machines at one native tick: an identical fixture. */
inline void endow(NativePair& pair, std::initializer_list<u8> seats) {
    pair.synchronize();
    for (const NativeOnlinePlay* play : {&pair.host, &pair.guest}) {
        for (const u8 seat : seats) {
            REQUIRE(play->scene()->actor(seat) != nullptr);
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): an identical fixture
            auto& save = const_cast<PlayerActor*>(play->scene()->actor(seat))->save();
            save.gold = kGold;
            save.progress().inventory.addKeys(1);
        }
    }
}

/** Presses `seat` of `play` out of the shop and through its stats page, a press each other
 * frame, until its lane is done; the devices handed back if that ended the visit. */
inline std::optional<u32> pressOut(NativePair& pair, NativeOnlinePlay& play, u8 seat) {
    const bool host = &play == &pair.host;
    std::optional<u32> handedBack;
    for (u32 at = 0; at < kWait && laneOf(play, seat).phase != ShopPhase::Done; ++at) {
        MenuInput press;
        press.start = at == 0;
        press.select = at > 0 && at % 2 == 0;
        const Menus menus = pressing(seat, press);
        if (const auto back = frame(pair, host ? menus : Menus{}, host ? Menus{} : menus)) {
            handedBack = back;
        }
    }
    REQUIRE(laneOf(play, seat).phase == ShopPhase::Done);
    return handedBack;
}

/** Plays frames until `play`'s visit has ended; the devices it handed back. */
inline u32 untilEnded(NativePair& pair, const NativeOnlinePlay& play) {
    for (u32 at = 0; at < kWait && visiting(play); ++at) {
        if (const auto back = frame(pair)) {
            return *back;
        }
    }
    FAIL("the shop visit did not end");
    return 0;
}

/** Whether the two machines' scenes, brought to one tick, agree. */
inline void checkAgreed(NativePair& pair) {
    pair.synchronize();
    std::array<std::optional<CanonicalDigestSink::Digest>, 2> digests;
    for (usize at = 0; at < digests.size(); ++at) {
        const PlayScene* scene = (at == 0 ? pair.host : pair.guest).scene();
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): digested as the room digests it
        digests.at(at) = const_cast<PlayScene*>(scene)->nativeAgreementDigest();
    }
    REQUIRE(digests[0]);
    CHECK(digests[0] == digests[1]);
    CHECK_FALSE(pair.hostSession.match().resyncing());
}

} // namespace gdl::test
