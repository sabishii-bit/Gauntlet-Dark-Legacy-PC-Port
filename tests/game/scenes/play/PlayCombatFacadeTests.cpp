#include <optional>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayCombatFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A seat changing its flight rules only affects its own body and party override",
          "[play-parts]") {

    PlaySessionContext session;
    PlayPartyFacade party(session);
    LevelSoundscape audio;
    PlayCombatFacade combat(audio, session, party);
    {
        PlayerRuntime player;
        player.actor.spawn(3, CharacterSave{}, nullptr, {0, 0, 0}, 0);
        party.addMember(std::move(player));
    }
    {
        PlayerRuntime player;
        player.actor.spawn(1, CharacterSave{}, nullptr, {0, 0, 0}, 0);
        party.addMember(std::move(player));
    }
    combat.setCheats(3, {.noTarget = true, .noclip = true});
    CHECK(session.cheats(3).noTarget);
    CHECK(party.simulation()[0].ghost);
    CHECK_FALSE(party.simulation()[1].ghost);
    combat.setCheats(-1, {.god = true});
    CHECK_FALSE(session.cheats(3).god);
    combat.setCheats(3, {});
    CHECK_FALSE(party.simulation()[0].ghost);
    combat.setPartyCountOverride(8);
    CHECK(session.partyCountOverride() == 4);
    combat.setPartyCountOverride(std::nullopt);
    CHECK_FALSE(session.partyCountOverride());
}
}
