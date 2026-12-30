#pragma once

#include <optional>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementReport.h"

namespace gdl::game {

struct ScheduledEntry {
    u8 addon = 0;
    u16 source = 0;
    s32 after = 0;
    std::optional<s32> every = std::nullopt;
    u16 limit = 1;
    PlayerRange players{};
};

struct StageMoment {
    u64 playTicks = 0;
    usize occupiedSeats = 0;
    bool isPartyLeaving = false;
    bool isBossFallen = false;
};

enum class StageTurnState : u8 { Waiting, Issued, Done, Dropped };

class ArrivalScheduleIterator {
public:
    ArrivalScheduleIterator(std::vector<ScheduledEntry> entries, u32 tickRate);

    std::optional<PlacementOrigin> offer(const StageMoment& moment);
    bool issue(const PlacementOrigin& turn);
    std::optional<StageTurnState> settle(const PlacementOrigin& turn, PlacementWord word,
                                         u64 playTicks);

private:
    struct OpenTurn {
        ScheduledEntry entry;
        u16 serial = 0;
        u64 due = 0;
        u32 furtherTries = 0;
        bool isIssued = false;

        PlacementOrigin origin() const noexcept;
        bool isDue(u64 playTicks) const noexcept;
        bool admits(usize occupiedSeats) const noexcept;
    };

    u64 ownTimeOf(const ScheduledEntry& entry, u16 serial) const noexcept;
    OpenTurn* find(const PlacementOrigin& turn, bool isIssued) noexcept;
    void openNext(OpenTurn& turn, u64 playTicks) const noexcept;
    void openAgain(OpenTurn& turn, u64 playTicks) const noexcept;

    std::vector<OpenTurn> m_turns;
    u32 m_tickRate = 0;
};

} // namespace gdl::game
