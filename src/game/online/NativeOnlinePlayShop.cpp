#include <algorithm>
#include <exception>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/netplay/OnlineParty.h"
#include "game/online/NativeOnlinePlayData.h"
#include "game/online/PartyStore.h"

namespace gdl::game {

void NativeOnlinePlay::Data::endTowerVisit(bool handBack) {
    const u32 fenced = towerShop.endNow(stageScene());
    if (handBack) {
        releasingDevices |= fenced;
    }
}

void NativeOnlinePlay::Data::saveLocals() {
    if (store == nullptr || selection == nullptr) {
        return;
    }
    try {
        store->autoSave(selection->localMembers());
    } catch (const std::exception& error) {
        log::warn("Online progress could not be saved: {}", error.what());
    }
}

void NativeOnlinePlay::Data::keepShopTrades(u64 through) {
    if (towerShop.keepAgreedSaveDue(epoch, through, *selection, *session)) {
        saveLocals();
    }
}

void NativeOnlinePlay::Data::saveShopTrades() {
    if (towerShop.visits().takeUnsaved()) {
        saveLocals();
    }
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::updateShop(const SessionInputs::Frame& devices) {
    completion.close();
    auto& match = session->match();
    auto& sync = match.shop();
    if (!shopFinished) {
        const auto local = selection->inputs(*session, devices);
        if (!local) {
            return fail(Failure::Input);
        }
        for (usize index = 0; index < session->seats().size(); ++index) {
            const auto seat = session->seats()[index];
            auto input = (*local)[index].menu;
            const auto lane =
                std::ranges::find(shop.session().lanes(), static_cast<s32>(seat),
                                  [](const ShopLane& value) { return value.member.player; });
            if (lane == shop.session().lanes().end()) {
                return fail(Failure::Party);
            }
            if (lane->phase == ShopPhase::Shopping) {
                const auto localDevice = selection->device(*session, seat);
                if (!localDevice) {
                    return fail(Failure::Input);
                }
                input =
                    shop.captureLocalInput(static_cast<s32>(seat), std::move(input), *localDevice);
            }
            const auto focus = shop.captureOnlinePointer(static_cast<s32>(seat), input);
            if (!sync.sample(seat, input, focus ? static_cast<s32>(*focus) : -1,
                             static_cast<u8>(lane->phase), lane->cursor)) {
                return fail(Failure::Input);
            }
        }
    }
    phase = Phase::Shopping;
    for (auto step = match.host() ? sync.advance() : sync.take(); step;
         step = match.host() ? std::nullopt : sync.take()) {
        for (usize seat = 0; seat < match.context().owners.size(); ++seat) {
            if (match.shopLaneGone(match.context().owners[seat], epoch, step->tick)) {
                shop.abandonLane(static_cast<s32>(seat));
                step->inputs[seat] = {};
                step->focus[seat] = -1;
            }
        }
        for (usize seat = 0; seat < step->focus.size(); ++seat) {
            if (match.host() && step->observedPhase[seat] != 255) {
                const auto lane =
                    std::ranges::find(shop.session().lanes(), static_cast<s32>(seat),
                                      [](const ShopLane& value) { return value.member.player; });
                if (lane == shop.session().lanes().end() ||
                    step->observedPhase[seat] != static_cast<u8>(lane->phase)) {
                    step->inputs[seat] = {};
                    step->focus[seat] = -1;
                } else if (step->focus[seat] == -1 && step->observedCursor[seat] != lane->cursor) {
                    step->inputs[seat].select = step->inputs[seat].back = false;
                }
            }
            if (step->focus[seat] >= 0 &&
                !shop.focusOnline(static_cast<s32>(seat), static_cast<usize>(step->focus[seat]))) {
                if (!match.host()) {
                    return fail(Failure::Presentation);
                }
                step->focus[seat] = -1;
                step->inputs[seat].select = step->inputs[seat].back = false;
            }
        }
        shop.setCuesHeard(NativeOnlinePlay::shopCuesHeard(match.host(), sync.held()));
        const bool finished = shop.update(1.0 / 60, step->inputs, &step->potions,
                                          match.host() ? &step->inputs : nullptr, !match.host());
        if (match.host() && !sync.publish(*step)) {
            return fail(Failure::Session);
        }
        if (finished && !shopFinished) {
            if (!shopSetup) {
                return fail(Failure::Scene);
            }
            Boundary next;
            next.sourceOwners = match.context().owners;
            next.sourceEpoch = epoch;
            next.scene = shopSetup->destination;
            next.members = shop.session().party();
            for (auto& member : next.members) {
                member.resultsCheckpoint.reset();
            }
            boundary = std::move(next);
            shopFinished = true;
            if (!sync.finish()) {
                return fail(Failure::Session);
            }
        }
    }
    if (match.host() && sync.finished()) {
        if (!prepareBoundary()) {
            return fail(Failure::Session);
        }
        phase = Phase::Loading;
    }
    return phase;
}

bool NativeOnlinePlay::canShop() const {
    const auto& data = *m_data;
    return data.phase == Phase::Playing && data.level && data.level->boundEpoch != 0 &&
           data.towerShop.canBegin(data.level->scene, data.level->driver, data.session->seats());
}
bool NativeOnlinePlay::openShop() {
    auto& data = *m_data;
    if (!canShop()) {
        return false;
    }
    std::vector<TowerShopLane> lanes;
    for (const u8 seat : data.session->seats()) {
        if (const auto device = data.selection->device(*data.session, seat)) {
            lanes.push_back({.seat = seat,
                             .device = *device,
                             .shops = TowerShop::seatShops(data.level->scene, seat)});
        }
    }
    if (!data.towerShop.begin(data.level->scene, data.level->driver, data.epoch,
                              std::move(lanes))) {
        return false;
    }
    data.pausedDevices &= ~data.towerShop.devices();
    data.releasingDevices &= ~data.towerShop.devices();
    if (data.appHaptics != nullptr) {
        data.appHaptics->stopRumble();
    }
    return true;
}
std::span<const TowerShopLane> NativeOnlinePlay::shopLanes() const {
    return m_data->towerShop.lanes();
}
void NativeOnlinePlay::updateShops(f64 seconds, const TowerShopVisits::Inputs& menus) {
    auto& data = *m_data;
    if (!data.towerShop.visiting()) {
        return;
    }
    if (!data.level) {
        data.endTowerVisit(true);
        return;
    }
    try {
        data.releasingDevices |= data.towerShop.update(
            seconds, menus, data.phase == Phase::Playing || data.phase == Phase::Resyncing,
            data.phase == Phase::Resyncing, data.level->scene, data.level->driver, data.epoch);
    } catch (const std::exception& error) {
        log::error("Online shop visit failed: {}", error.what());
        data.fail(Failure::Presentation);
    }
}
u32 NativeOnlinePlay::shopDevices() const {
    return m_data->towerShop.devices();
}
void NativeOnlinePlay::endShopVisit() {
    m_data->endTowerVisit(false);
}

}
