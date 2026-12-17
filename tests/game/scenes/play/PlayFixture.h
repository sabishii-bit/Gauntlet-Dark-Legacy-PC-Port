#pragma once
#include <utility>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/LevelWorld.h"
#include "game/level/TriggerCues.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionAdapter.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::test {

struct PlayFixture {
    game::LevelWorld world;
    game::LevelSoundscape audio;
    game::TriggerCues triggerCues;
    game::PlaySessionContext session;
    game::PlayPartyFacade party{session};
    game::PlayCombatFacade combat{audio, session, party};
    game::PlayDialogueMediator dialogue{audio, session, party};
    game::PlayTravelState travel{audio, session, party, combat, dialogue};
    game::PlayCameraChain cameras{session, party, combat, travel};
    game::PlayOutputJournal output{audio, triggerCues, session, party, combat, travel, cameras};
    game::PlayHudFacade hudLayer{audio, session, party, combat, dialogue, travel, cameras};
    game::PlayConsoleFacade console{audio, session, party, combat};
    game::PlayEncounterMediator encounter{audio,  session, party,  combat,
                                          travel, cameras, output, hudLayer};
    game::PlayMotionAdapter motion{audio,  session, party,    combat,   dialogue,
                                   travel, cameras, hudLayer, encounter};
    game::PlayPickupMediator loot{audio, session, party, combat, dialogue, output, hudLayer};

    PlayFixture() { session.bindWorld(world); }
    void add(s32 seat, Vec3 position = {0, 0, 0}) {
        {
            game::PlayerRuntime player;
            player.actor.spawn(seat, game::CharacterSave{}, nullptr, position, 0);
            party.addMember(std::move(player));
        }
    }
};

}
