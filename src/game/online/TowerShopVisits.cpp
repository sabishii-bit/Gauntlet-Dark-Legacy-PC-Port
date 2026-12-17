#include "game/online/TowerShopVisits.h"

#include <algorithm>
#include <utility>

namespace gdl::game {

TowerShopVisits::Closing TowerShopVisits::closing(const Situation& situation) {
    if (!situation.playing) {
        return Closing::Now;
    }
    if (situation.resyncing) {
        return Closing::Stays;
    }
    if (situation.screenFinished || situation.localHintReader || situation.departing) {
        return Closing::Ends;
    }
    return Closing::Stays;
}

void TowerShopVisits::begin(std::vector<TowerShopLane> lanes) {
    m_lanes = std::move(lanes);
    m_visiting = true;
}

void TowerShopVisits::end() {
    m_lanes.clear();
    m_visiting = false;
}

u32 TowerShopVisits::devices() const {
    u32 mask = 0;
    for (const TowerShopLane& lane : m_lanes) {
        mask |= 1U << static_cast<u32>(lane.device);
    }
    return mask;
}

bool TowerShopVisits::abandon(u8 seat) {
    for (TowerShopLane& lane : m_lanes) {
        if (lane.seat == seat && lane.shops) {
            lane.shops = false;
            return true;
        }
    }
    return false;
}

std::vector<u8> TowerShopVisits::leavers() const {
    std::vector<u8> seats;
    for (const TowerShopLane& lane : m_lanes) {
        if (lane.shops) {
            seats.push_back(lane.seat);
        }
    }
    std::ranges::sort(seats);
    return seats;
}

void TowerShopVisits::leavesQueued(u64 epoch, std::vector<u8> seats) {
    if (!seats.empty()) {
        m_queuedLeaves.push_back({.epoch = epoch, .seats = std::move(seats)});
    }
}

void TowerShopVisits::clear() {
    end();
    m_queuedLeaves.clear();
}

} // namespace gdl::game
