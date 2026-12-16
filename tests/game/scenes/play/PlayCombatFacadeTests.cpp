#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayCombatFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A seat changing its flight rules only affects its own body and party override",
          "[play-parts]") {

    PlaySessionState session;
    PlayPartyFacade party(session);
    LevelSoundscape audio;
    PlayCombatFacade combat(audio, session, party);
    party.players.emplace_back().actor.spawn(3, CharacterSave{}, nullptr, {0, 0, 0}, 0);
    party.players.emplace_back().actor.spawn(1, CharacterSave{}, nullptr, {0, 0, 0}, 0);
    combat.setCheats(3, {.noTarget = true, .noclip = true});
    CHECK(session.cheats(3).noTarget);
    CHECK(party.players[0].ghost);
    CHECK_FALSE(party.players[1].ghost);
    combat.setCheats(-1, {.god = true});
    CHECK_FALSE(session.cheats(3).god);
    combat.setCheats(3, {});
    CHECK_FALSE(party.players[0].ghost);
    combat.setPartyCountOverride(8);
    CHECK(session.sim.partyCountOverride == 4);
    combat.setPartyCountOverride(std::nullopt);
    CHECK_FALSE(session.sim.partyCountOverride);
}
}
