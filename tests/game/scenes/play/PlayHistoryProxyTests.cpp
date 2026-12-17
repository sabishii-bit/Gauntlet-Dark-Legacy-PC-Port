#include <catch2/catch_test_macros.hpp>

#include "game/level/SpawnedObjects.h"
#include "game/scenes/play/PlayHistoryProxy.h"
namespace {
using namespace gdl;
using namespace gdl::game;
TEST_CASE("History retains the originator's snapshot identity", "[play-parts]") {
    SpawnedObjects objects;
    SpawnedObjects other;
    PlayHistoryProxy history{objects};
    SpawnedObjects::LocalSnapshot saved;
    REQUIRE(history.saveLocal(saved));
    CHECK(history.canRestoreLocal(saved));
    CHECK_FALSE(PlayHistoryProxy{other}.canRestoreLocal(saved));
    CHECK(history.restoreLocal(saved));
}
}
