#include "game/addons/play/StagePaletteBuilder.h"

#include <set>

namespace gdl::game {

std::vector<StagePaletteRow> StagePaletteBuilder::build(const StageSchedule& schedule) {
    std::set<StagePaletteRow> needed;
    for (const StageArrival& arrival : schedule.arrivals) {
        needed.insert(arrival.paletteRow);
    }
    return {needed.begin(), needed.end()};
}

} // namespace gdl::game
