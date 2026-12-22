#pragma once

#include <array>
#include <span>
#include <vector>

#include "engine/core/Types.h"

#include "game/characters/CharacterProfile.h"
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
 * of its lanes leave the shop when it does, the Leaves each visit queued, and which of its
 * players' trades the room has agreed and when they are due a save. */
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
    /** A seat's trade or Leave as the shared game ran it at `tick`, with its record after it. */
    struct Receipt {
        u64 epoch = 0;
        u64 tick = 0;
        u8 seat = 0;
        bool leaves = false;
        CharacterProfile profile;
        bool operator==(const Receipt&) const = default;
    };
    struct Settlement {
        std::vector<Receipt> receipts;
        bool saveDue = false; ///< a visit's last Leave is among them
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
    /** False for a receipt already taken or settled, or of an epoch gone by. */
    bool receipt(Receipt receipt);
    /** Takes, in tick order, `epoch`'s receipts at or before `through`, which the room agreed. */
    Settlement settle(u64 epoch, u64 through);
    void forgetUnsettled();
    void regroup(u64 previous, u64 next) {
        for (auto& leaves : m_queuedLeaves) {
            if (leaves.epoch == previous) {
                leaves.epoch = next;
            }
        }
    }
    /** Whether a trade settled since the last save is unsaved; it counts as saved from now. */
    bool takeUnsaved();
    void clear();

private:
    struct Mark {
        u64 epoch = 0;
        u64 tick = 0;
    };
    bool lastLeave(u64 epoch, u8 seat);
    std::vector<TowerShopLane> m_lanes;
    std::vector<QueuedLeaves> m_queuedLeaves;
    std::vector<Receipt> m_receipts;
    std::array<Mark, kSeats> m_settled{};
    std::array<bool, kSeats> m_unsaved{};
    bool m_visiting = false;
};

} // namespace gdl::game
