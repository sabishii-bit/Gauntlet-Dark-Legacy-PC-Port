#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/play/ArrivalScheduleIterator.h"
#include "game/addons/play/LanePacingStrategy.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayTicksAdapter.h"
#include "game/addons/play/StageScheduleBuilder.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/ConsoleStageFacade.h"

namespace gdl::game {

class AddonPlayMediator;

class PlayArrivalMediator {
public:
    PlayArrivalMediator(const PlayLevelContext& level, PlayPartyFacade& party,
                        PlayCombatFacade& combat, PlayConsoleFacade& console,
                        PlayCameraFacade& cameras, PlayEncounterMediator& encounter,
                        PlayTravelFacade& travel);

    void open(AddonPlayMediator* addons);
    void noteStageOpened() const;
    void close();

    std::optional<ConsoleAction> offerLine();
    void settleStep(std::vector<PlacementReport>& reports, f64 deltaSeconds);

private:
    struct IssuedTurn {
        PlacementOrigin origin;
        u8 asked = 0;
    };

    struct RunningSchedule {
        StageSchedule stage;
        ArrivalScheduleIterator turns;
        PlayTicksAdapter clock;
        LanePacingStrategy lane{};
        std::optional<IssuedTurn> issued = std::nullopt;
    };

    StageSchedule loadedSchedule();
    std::optional<ConsoleAction> lineOf(const PlacementOrigin& turn);
    void settle(const IssuedTurn& turn, const PlacementReport& report);
    void tell(const IssuedTurn& turn, const PlacementReport& report) const;
    u8 lowestSeat() const;

    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayConsoleFacade& m_console;
    ConsoleStageFacade m_stage;

    AddonPlayMediator* m_addons = nullptr;
    std::optional<std::string> m_actingStage;
    std::optional<RunningSchedule> m_schedule;
};

} // namespace gdl::game
