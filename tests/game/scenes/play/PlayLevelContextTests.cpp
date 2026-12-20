#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "FakeRenderDevice.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayLevelContext.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A level connection exposes a read-only world until the scene releases the device",
          "[play-parts]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    PlayLevelContext level;
    static_assert(std::is_same_v<decltype(level.world()), const LevelWorld*>);
    CHECK_FALSE(level.hasDevice());
    level.connect(&world, &device);
    CHECK(level.world() == &world);
    CHECK(level.hasDevice());
    CHECK_FALSE(level.isOpen());
    level.markOpen();
    const auto generation = level.generation();
    level.invalidateSnapshots();
    CHECK(level.generation() == generation + 1);
    CHECK(level.isOpen());
    level.close();
    CHECK_FALSE(level.isOpen());
    CHECK_FALSE(level.hasDevice());
    CHECK(level.world() == nullptr);
}

TEST_CASE("Play overrides are bounded without changing the natural party size or granting unknown "
          "seats cheats",
          "[play-parts]") {

    const PlayLevelContext session;
    PlayPartyFacade party{session};
    CHECK(party.partyCount(0) == 0);
    party.overridePartyCount(0);
    CHECK(party.partyCount(3) == 1);
    party.overridePartyCount(7);
    CHECK(party.partyCount(2) == 4);
    party.setCheats(3, {.god = true});
    CHECK(party.cheats(3).god);
    CHECK_FALSE(party.cheats(-1).god);
    CHECK_FALSE(party.cheats(4).god);
    party.overridePartyCount(std::nullopt);
    CHECK(party.partyCount(2) == 2);
}

TEST_CASE("Control history restores simulation flags without reconnecting a closed session",
          "[play-parts]") {
    test::PlayFixture stage;
    auto& session = stage.session;
    auto& party = stage.party;
    auto& travel = stage.travel;
    auto& combat = stage.combat;
    session.markOpen();
    party.setCheats(2, {.noclip = true});
    travel.depart();
    combat.advanceTime(3.5f);
    PlayControlState saved;
    const auto capture = [&](PlayControlState& state) {
        party.saveControl(state);
        travel.saveControl(state);
        combat.saveControl(state);
    };
    capture(saved);
    party.clearCheats();
    travel.cancelDeparture();
    combat.clearClocks();
    session.close();
    PlayControlState current;
    capture(current);
    CHECK_FALSE((current == saved));
    party.restoreControl(saved);
    travel.restoreControl(saved);
    combat.restoreControl(saved);
    capture(current);
    CHECK((current == saved));
    CHECK_FALSE(session.isOpen());
    CHECK(travel.leaving());
    CHECK(party.cheats(2).noclip);
    CHECK(combat.playSeconds() == 3.5f);
}
}
