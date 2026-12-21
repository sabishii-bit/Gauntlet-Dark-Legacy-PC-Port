#include "expansions/shared/app/LegendsTravel.h"

#include <utility>

namespace gdl::game {

LegendsVisitStep legendsVisitStep(LegendsArrival arrival, bool visitUnderWay) {
    return {.starts = !visitUnderWay,
            .parks = arrival == LegendsArrival::Console && !visitUnderWay};
}

LegendsOpening legendsDeparture(LegendsPlatform platform, std::filesystem::path directory,
                                bool coinRoom) {
    return {.platform = platform,
            .directory = std::move(directory),
            .arrival = LegendsArrival::Departure,
            .parksSource = coinRoom && platform == LegendsPlatform::Dreamcast};
}

PlayOptions gatewayHomeArrival() {
    PlayOptions options;
    options.welcome = false;
    options.arriving = true;
    options.arrivalWorld = 0; // the entrance's start marker (towerMarkerOf), where a game begins
    return options;
}

} // namespace gdl::game
