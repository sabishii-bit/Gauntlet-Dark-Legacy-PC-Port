#pragma once

#include <optional>

#include "engine/core/Types.h"

#include "game/addons/play/PlacementReport.h"
#include "game/console/SpawnRequest.h"
#include "game/level/LevelCatalog.h"
#include "game/scenes/PlacementLineAdapter.h"
#include "game/scenes/PlacementStance.h"
#include "game/scenes/ThingPlacementFacade.h"

namespace gdl::game {

class ConsoleStageFacade;

class PlacementLineCommand {
public:
    explicit PlacementLineCommand(ConsoleStageFacade& stage) : m_stage(stage), m_placing(stage) {}

    PlacementReport execute(const PlacementLineAdapter::Reading& line);

private:
    struct Answer {
        PlacementWord word = PlacementWord::Placed;
        s32 placed = 0;
    };

    Answer answerTo(const PlacementLineAdapter::Reading& line);
    Answer place(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                 const PlacementStance& stance);
    bool hasFloor(const PlacementStance& stance, s32 count) const;
    bool hasRoom(const SpawnRequest& thing) const;

    ConsoleStageFacade& m_stage;
    ThingPlacementFacade m_placing;
};

} // namespace gdl::game
