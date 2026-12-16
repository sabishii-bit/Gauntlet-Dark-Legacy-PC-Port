#pragma once
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/LevelWorld.h"
#include "game/level/TriggerCues.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionAdapter.h"
#include "game/scenes/play/PlayOutputMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::test {

struct PlayFixture {
    game::LevelWorld world;
    game::LevelSoundscape audio;
    game::TriggerCues triggerCues;
    game::PlaySessionState session;
    game::PlayPartyFacade party{session};
    game::PlayCombatFacade combat{audio, session, party};
    game::PlayDialogueMediator dialogue{audio, session, party};
    game::PlayTravelState travel{audio, session, party, combat, dialogue};
    game::PlayCameraMediator cameras{session, party, combat, travel};
    game::PlayOutputMediator output{audio, triggerCues, session, party, combat, travel, cameras};
    game::PlayHudFacade hudLayer{audio, session, party, combat, dialogue, travel, cameras};
    game::PlayConsoleFacade console{audio, session, party, combat};
    game::PlayEncounterMediator encounter{audio,  session, party,  combat,
                                          travel, cameras, output, hudLayer};
    game::PlayMotionAdapter motion{audio,  session, party,    combat,   dialogue,
                                   travel, cameras, hudLayer, encounter};
    game::PlayPickupMediator loot{audio, session, party, combat, dialogue, output, hudLayer};

    PlayFixture() { session.world = &world; }
    void add(s32 seat, Vec3 position = {0, 0, 0}) {
        party.players.emplace_back().actor.spawn(seat, game::CharacterSave{}, nullptr, position, 0);
    }
};

}
