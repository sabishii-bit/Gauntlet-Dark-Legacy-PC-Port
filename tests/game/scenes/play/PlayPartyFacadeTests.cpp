#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("The exit sees party indices while stillness and saves follow seat numbers",
          "[play-parts]") {

    const PlayLevelContext session;
    PlayPartyFacade party(session);
    for (const s32 seat : {3, 0, 2}) {
        {
            PlayerRuntime player;
            player.actor.spawn(seat, CharacterSave{}, nullptr, {0, 0, 0}, 0);
            if (seat == 3) {
                player.life = PlayerLife::Dying;
            }
            player.ghost = seat == 0;
            party.addMember(std::move(player));
        }
    }
    SessionInputs::Frame input{};
    input[2].move.magnitude = 1;
    const auto moving = party.portalVisitors(&input);
    REQUIRE(moving.size() == 1);
    CHECK(moving.front().partyIndex == 2);
    CHECK_FALSE(moving.front().still);
    input[2].move.magnitude = 0;
    const auto stopped = party.portalVisitors(&input);
    REQUIRE(stopped.size() == 1);
    CHECK(stopped.front().still);
    party.setSaveSlot(0, 7);
    CHECK(party.members()[1].slot == 7);
    CHECK_FALSE(party.members()[0].slot);
    CHECK(party.fallen(3));
    CHECK_FALSE(party.fallen(2));
}

TEST_CASE("Party history rejects snapshots with an incompatible roster", "[play-parts]") {
    const PlayLevelContext session;
    PlayPartyFacade party(session);
    const TowerCeremonies ceremonies{};
    PlayPartyFacade::HistoryRecord saved;
    party.saveLocal(saved);
    REQUIRE(party.admits(saved, ceremonies));
    PlayerRuntime player;
    player.actor.spawn(1, CharacterSave{}, nullptr, {}, 0);
    party.addMember(std::move(player));
    CHECK_FALSE(party.admits(saved, ceremonies));
}

TEST_CASE("Unlocking the tower counts only the players who stayed", "[play-parts]") {
    const PlayLevelContext level;
    PlayPartyFacade party(level);
    PlayerRuntime guest;
    guest.departed = true;
    party.addMember(std::move(guest));
    CHECK(party.unlockTower() == 0);
    party.addMember(PlayerRuntime{});
    CHECK(party.unlockTower() == 1);
}
}
