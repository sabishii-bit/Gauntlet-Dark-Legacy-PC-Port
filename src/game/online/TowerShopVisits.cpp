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

bool TowerShopVisits::receipt(Receipt receipt) {
    if (receipt.seat >= kSeats) {
        return false;
    }
    const Mark& settled = m_settled.at(receipt.seat);
    if (receipt.epoch < settled.epoch ||
        (receipt.epoch == settled.epoch && receipt.tick <= settled.tick)) {
        return false;
    }
    const bool held = std::ranges::any_of(m_receipts, [&receipt](const Receipt& kept) {
        return kept.epoch == receipt.epoch && kept.tick == receipt.tick &&
               kept.seat == receipt.seat;
    });
    if (held) {
        return false;
    }
    m_receipts.push_back(std::move(receipt));
    return true;
}

TowerShopVisits::Settlement TowerShopVisits::settle(u64 epoch, u64 through) {
    std::erase_if(m_receipts, [epoch](const Receipt& kept) { return kept.epoch < epoch; });
    std::erase_if(m_queuedLeaves,
                  [epoch](const QueuedLeaves& visit) { return visit.epoch < epoch; });
    Settlement settlement;
    for (auto kept = m_receipts.begin(); kept != m_receipts.end();) {
        if (kept->epoch == epoch && kept->tick <= through) {
            settlement.receipts.push_back(std::move(*kept));
            kept = m_receipts.erase(kept);
        } else {
            ++kept;
        }
    }
    std::ranges::sort(settlement.receipts, {},
                      [](const Receipt& kept) { return std::pair{kept.tick, kept.seat}; });
    for (const Receipt& settled : settlement.receipts) {
        m_settled.at(settled.seat) = {.epoch = epoch, .tick = settled.tick};
        if (!settled.leaves) {
            m_unsaved.at(settled.seat) = true;
        } else if (lastLeave(epoch, settled.seat)) {
            settlement.saveDue = true;
        }
    }
    if (settlement.saveDue) {
        m_unsaved.fill(false);
    }
    return settlement;
}

bool TowerShopVisits::lastLeave(u64 epoch, u8 seat) {
    const auto visit = std::ranges::find_if(m_queuedLeaves, [&](const QueuedLeaves& queued) {
        return queued.epoch == epoch && std::ranges::contains(queued.seats, seat);
    });
    if (visit == m_queuedLeaves.end()) {
        return true;
    }
    std::erase(visit->seats, seat);
    if (!visit->seats.empty()) {
        return false;
    }
    m_queuedLeaves.erase(visit);
    return true;
}

void TowerShopVisits::forgetUnsettled() {
    m_receipts.clear();
}

bool TowerShopVisits::takeUnsaved() {
    const bool unsaved = std::ranges::contains(m_unsaved, true);
    m_unsaved.fill(false);
    return unsaved;
}

void TowerShopVisits::clear() {
    end();
    m_queuedLeaves.clear();
    m_receipts.clear();
    m_settled = {};
    m_unsaved = {};
}

} // namespace gdl::game
