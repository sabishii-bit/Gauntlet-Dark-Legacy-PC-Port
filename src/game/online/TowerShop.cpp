#include "game/online/TowerShop.h"

#include <algorithm>
#include <array>
#include <exception>
#include <utility>
#include <variant>

#include "engine/core/Log.h"

#include "game/level/LevelWorld.h"
#include "game/netplay/OnlineParty.h"
#include "game/players/PlayerActor.h"
#include "game/shop/ShopOrders.h"

namespace gdl::game {

bool TowerShop::openFor(RenderDevice& device, const GameServices& services, const PlayScene& stage,
                        std::span<const u8> localSeats) {
    close(nullptr);
    const LevelWorld* world = stage.world();
    if (world == nullptr || !world->isTower() || world->imported() != nullptr ||
        stage.towerShop() == nullptr) {
        return true;
    }
    std::vector<PartyMember> local;
    for (PartyMember& member : stage.party()) {
        if (std::ranges::contains(localSeats, static_cast<u8>(member.player))) {
            local.push_back(std::move(member));
        }
    }
    return m_screen.openLive(device, services, local, *stage.towerShop(), world->ref().name);
}

void TowerShop::close(PlayScene* scene) {
    endNow(scene);
    m_screen.close();
    m_visits.clear();
}

bool TowerShop::seatShops(const PlayScene& scene, u8 seat) {
    const PlayerRuntime* runtime = scene.runtime(seat);
    return runtime != nullptr && runtime->life == PlayerLife::Standing && !runtime->departed &&
           scene.takesShopOrders(seat);
}

bool TowerShop::canBegin(const PlayScene& scene, const NativeRollbackDriver& driver,
                         std::span<const u8> localSeats) const {
    if (!isOpen() || visiting() || scene.towerShop() == nullptr || scene.leaving() ||
        departing(scene, driver)) {
        return false;
    }
    const s32 reader = scene.hintScrollOwner();
    if (std::ranges::any_of(localSeats, [reader](u8 seat) { return seat == reader; })) {
        return false;
    }
    return std::ranges::any_of(localSeats, [&scene](u8 seat) { return seatShops(scene, seat); });
}

bool TowerShop::begin(PlayScene& scene, NativeRollbackDriver& driver, u64 epoch,
                      std::vector<TowerShopLane> lanes) {
    if (!isOpen() || visiting()) {
        return false;
    }
    std::vector<PartyMember> members;
    std::array<s32, TowerShopVisits::kSeats> slots{};
    for (const TowerShopLane& lane : lanes) {
        if (!driver.clearPendingInput(lane.seat)) {
            return false;
        }
        if (scene.actor(lane.seat) == nullptr) {
            continue;
        }
        PartyMember member;
        member.player = lane.seat;
        member.save = shown(scene, driver, epoch, lane.seat);
        member.fallen = !lane.shops;
        members.push_back(std::move(member));
        slots.at(lane.seat) = lane.device;
    }
    m_screen.settleLook();
    if (members.empty() || !m_screen.beginVisit(members, slots)) {
        return false;
    }
    m_visits.begin(std::move(lanes));
    m_holdsMusic = !m_screen.keepsWorldMusic();
    if (m_holdsMusic) {
        scene.holdMusic(true);
    }
    return true;
}

u32 TowerShop::update(f64 seconds, TowerShopVisits::Inputs menus, bool playing, bool resyncing,
                      PlayScene& scene, NativeRollbackDriver& driver, u64 epoch) {
    if (!visiting()) {
        return 0;
    }
    const auto closing = TowerShopVisits::closing({.playing = playing,
                                                   .resyncing = resyncing,
                                                   .localHintReader = localHintReader(scene),
                                                   .departing = departing(scene, driver),
                                                   .screenFinished = false});
    if (closing == TowerShopVisits::Closing::Now) {
        return endNow(&scene);
    }
    if (closing == TowerShopVisits::Closing::Ends) {
        return end(scene, driver, epoch);
    }
    if (resyncing) {
        return 0;
    }
    std::array<s32, TowerShopVisits::kSeats> potions{};
    for (const TowerShopLane& lane : m_visits.lanes()) {
        if (lane.shops && !scene.takesShopOrders(lane.seat) && m_visits.abandon(lane.seat)) {
            m_screen.abandonLane(lane.seat);
        }
        if (!lane.shops || scene.actor(lane.seat) == nullptr) {
            continue;
        }
        m_screen.followLive(lane.seat, shown(scene, driver, epoch, lane.seat));
        const usize queued = driver.queuedShopOrders(lane.seat);
        if (queued + 1 >= NativeRollbackDriver::kShopOrders) {
            MenuInput& input = menus.at(lane.seat);
            input.select = input.back = input.tradeInPlace = false;
            input.pointerPressed = input.pointerBack = false;
        }
        potions.at(lane.seat) = towerShopPotion(epoch, driver.sampleTick() + queued, lane.seat);
    }
    const bool finished = m_screen.update(seconds, menus, &potions);
    for (const LiveShopTrade& trade : m_screen.takeLiveTrades()) {
        if (!driver.queueShopOrder(static_cast<u8>(trade.seat), trade.order)) {
            log::warn("Online shop: an order of seat {} could not be queued", trade.seat);
        }
    }
    return finished ? end(scene, driver, epoch) : 0;
}

u32 TowerShop::end(PlayScene& scene, NativeRollbackDriver& driver, u64 epoch) {
    std::vector<u8> leaving;
    for (const u8 seat : m_visits.leavers()) {
        if (driver.queueShopOrder(seat, {.kind = ShopOrder::Kind::Leave, .row = 0})) {
            leaving.push_back(seat);
        } else {
            log::warn("Online shop: seat {} could not leave the shop", seat);
        }
    }
    m_visits.leavesQueued(epoch, std::move(leaving));
    return endNow(&scene);
}

u32 TowerShop::endNow(PlayScene* scene) {
    if (!visiting()) {
        return 0;
    }
    const u32 fenced = m_visits.devices();
    m_screen.endVisit();
    if (m_holdsMusic && scene != nullptr) {
        try {
            scene->holdMusic(false);
        } catch (const std::exception& error) {
            log::warn("Online shop: the Tower's music could not be let go: {}", error.what());
        }
    }
    m_holdsMusic = false;
    m_visits.end();
    return fenced;
}

void TowerShop::holdMusic(PlayScene& scene) const {
    if (m_holdsMusic) {
        scene.holdMusic(true);
    }
}

void TowerShop::requeue(NativeRollbackDriver& driver,
                        const std::array<std::vector<ShopOrder>, InputCommand::kSeats>& orders) {
    for (usize seat = 0; seat < orders.size(); ++seat) {
        for (const ShopOrder& order : orders.at(seat)) {
            if (!driver.queueShopOrder(static_cast<u8>(seat), order)) {
                log::warn("Online shop: an order of seat {} was lost to a resync", seat);
            }
        }
    }
}

void TowerShop::takeReceipts(std::span<const PlayScene::OutputLedger::Action> actions,
                             std::span<const u8> localSeats) {
    for (const auto& action : actions) {
        const auto* receipt = std::get_if<PlayScene::ShopReceiptOutput>(&action.event.payload);
        if (receipt != nullptr && action.kind == PlayScene::OutputLedger::ActionKind::Commit &&
            std::ranges::contains(localSeats, receipt->seat)) {
            m_visits.receipt({.epoch = action.event.id.epoch,
                              .tick = action.event.id.tick,
                              .seat = receipt->seat,
                              .leaves = receipt->leaves,
                              .profile = receipt->profile});
        }
    }
}

TowerShop::Kept TowerShop::keepAgreed(u64 epoch, u64 through, OnlineParty& selection,
                                      const OnlineSession& session) {
    const auto settlement = m_visits.settle(epoch, through);
    Kept kept{.progress = false, .saveDue = settlement.saveDue};
    for (const auto& receipt : settlement.receipts) {
        if (selection.checkpointSeat(session, receipt.seat, receipt.profile)) {
            kept.progress = true;
        } else {
            log::warn("Online shop: seat {}'s agreed record is not its character's", receipt.seat);
        }
    }
    return kept;
}

void TowerShop::render(RenderDevice& device, const Mat4& projection, f32 width, f32 height) {
    m_screen.render(device, projection, width, height);
}

bool TowerShop::localHintReader(const PlayScene& scene) const {
    const s32 reader = scene.hintScrollOwner();
    return std::ranges::any_of(m_visits.lanes(),
                               [reader](const TowerShopLane& lane) { return lane.seat == reader; });
}

bool TowerShop::departing(const PlayScene& scene, const NativeRollbackDriver& driver) {
    return scene.gatewayRequest().has_value() || driver.tentativeTerminal().has_value();
}

CharacterSave TowerShop::shown(const PlayScene& scene, const NativeRollbackDriver& driver,
                               u64 epoch, u8 seat) {
    const PlayerActor* actor = scene.actor(seat);
    const ShopCatalog* catalog = scene.towerShop();
    const ClassStats* stats = scene.classStats(actor->save().character);
    if (catalog == nullptr || stats == nullptr) {
        return actor->save();
    }
    return projectShopOrders(actor->save(), *stats, *catalog, driver.unsimulatedShopOrders(seat),
                             epoch, seat);
}

} // namespace gdl::game
