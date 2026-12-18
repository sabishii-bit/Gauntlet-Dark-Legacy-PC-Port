#pragma once
#include <utility>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/LevelWorld.h"
#include "game/level/TriggerCues.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayMotionMediator.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::test {

struct PlayFixture {
    game::LevelWorld world;
    game::LevelSoundscape audio;
    game::TriggerCues triggerCues;
    game::PlayLevelContext session;
    game::PlayPartyFacade party{session};
    game::PlayCombatFacade combat{audio, session, party};
    game::PlayDialogueMediator dialogue{audio, session, party};
    game::PlayTravelFacade travel{audio, session, party, combat, dialogue};
    game::PlayCameraFacade cameras{party, combat, travel};
    game::PlayOutputFacade output{audio, triggerCues, session, party, combat, travel, cameras};
    game::PlayHudFacade hudLayer{audio, session, party, combat, dialogue, travel, cameras};
    game::PlayConsoleFacade console{audio, session, party, combat};
    game::PlayEncounterMediator encounter{audio,  session, party,  combat,
                                          travel, cameras, output, hudLayer};
    game::PlayMotionMediator motion{audio,    session, party,    combat,
                                    dialogue, cameras, hudLayer, encounter};
    game::PlayPickupMediator loot{audio,    session, party,    combat,
                                  dialogue, output,  hudLayer, travel};

    PlayFixture() {
        session.connect(&world, nullptr);
        combat.connectLevel(&world, nullptr);
        party.connectLevel(&world, nullptr);
        hudLayer.connectLevel(&world, nullptr);
        console.connectLevel(&world, nullptr);
        dialogue.connectLevel(&world, nullptr);
        cameras.connectLevel(&world);
        travel.connectLevel(&world);
        encounter.connectLevel(&world);
        output.connectLevel(&world);
    }
    void arrange(usize index, auto setup) {
        game::PlayPartyFacade::HistoryRecord saved;
        party.saveLocal(saved);
        setup(saved.players.at(index).simulation);
        game::TowerCeremonies ceremonies;
        party.restoreLocal(saved, ceremonies);
    }
    void add(s32 seat, Vec3 position = {0, 0, 0}) {
        {
            game::PlayerRuntime player;
            player.actor.spawn(seat, game::CharacterSave{}, nullptr, position, 0);
            party.addMember(std::move(player));
        }
    }
};

}
