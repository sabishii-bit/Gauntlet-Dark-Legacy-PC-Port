#pragma once

#include <array>
#include <span>
#include <vector>

#include "engine/core/Types.h"

#include "game/widgets/MenuInput.h"

namespace gdl::game {

/** One of this machine's seats in its visit to the online Tower's shop, read from `device`.
 * `shops` is false for a seat that cannot trade, whose lane stays done until the visit ends. */
struct TowerShopLane {
    u8 seat = 0;
    s32 device = 0;
    bool shops = false;
    bool operator==(const TowerShopLane&) const = default;
};

/** The rules of one machine's visits to the online Tower's shop: when a visit gives way, which
 * of its lanes leave the shop when it does, and the Leaves each visit queued. */
class TowerShopVisits {
public:
    static constexpr usize kSeats = 4;
    using Inputs = std::array<MenuInput, kSeats>;
    enum class Closing : u8 { Stays, Ends, Now };
    struct Situation {
        bool playing = true;
        bool resyncing = false;
        bool localHintReader = false;
        bool departing = false;
        bool screenFinished = false;
    };
    struct QueuedLeaves {
        u64 epoch = 0;
        std::vector<u8> seats;
        bool operator==(const QueuedLeaves&) const = default;
    };

    static Closing closing(const Situation& situation);

    void begin(std::vector<TowerShopLane> lanes);
    void end();
    bool visiting() const { return m_visiting; }
    std::span<const TowerShopLane> lanes() const { return m_lanes; }
    u32 devices() const;
    bool abandon(u8 seat);
    std::vector<u8> leavers() const;
    void leavesQueued(u64 epoch, std::vector<u8> seats);
    std::span<const QueuedLeaves> queuedLeaves() const { return m_queuedLeaves; }
    void clear();

private:
    std::vector<TowerShopLane> m_lanes;
    std::vector<QueuedLeaves> m_queuedLeaves;
    bool m_visiting = false;
};

} // namespace gdl::game
