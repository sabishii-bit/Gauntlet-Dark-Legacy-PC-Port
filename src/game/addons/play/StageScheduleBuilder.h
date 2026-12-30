#pragma once

#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/ArrivalScheduleIterator.h"
#include "game/addons/play/PlacementLine.h"

namespace gdl::game {

struct StagePaletteRow {
    usize addon = 0;
    u8 paletteEntry = 0;

    bool operator==(const StagePaletteRow& other) const = default;
};

struct StageArrival {
    u8 place = 0;
    u16 source = 0;
    std::shared_ptr<const PlayableAddon> addon;
    StagePaletteRow paletteRow;
    StageListEntry entry;
};

struct StageSchedule {
    std::vector<StageArrival> arrivals;

    std::vector<ScheduledEntry> entries() const;
    const StageArrival* arrivalOf(const PlacementOrigin& turn) const noexcept;
    void leaveOut(std::span<const StagePaletteRow> rows);
};

class StageScheduleBuilder {
public:
    static StageSchedule build(const AddonPlaySet& set, std::string_view stage,
                               std::span<const StagePaletteRow> leftOut);
};

} // namespace gdl::game
