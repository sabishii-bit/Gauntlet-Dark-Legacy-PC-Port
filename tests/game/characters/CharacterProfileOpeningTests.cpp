#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "game/characters/CharacterProfile.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Progression.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A stage profile carries the evolved party member with the live wallet banked",
          "[character-profile][stage-opening]") {
    CharacterSave local;
    local.name = GENERATE("KNIGHT", "EGG911");
    local.character = 3;
    local.color = 2;
    local.gold = 500;
    local.progress().health = 900;
    local.classes[0].experience = 1200;
    local.classUnlock = 3;
    local.moviesSeen = {"local"};
    local.gatewaysAnnounced = true;
    const auto starting = CharacterProfile::capture(local);
    REQUIRE(starting);
    auto warm = starting->gameplayCopy();
    const s32 change = GENERATE(-500, 0, 321);
    warm.gold += change;
    warm.levelTotal = 9;
    warm.helpSeen = {0, 5, 150};
    auto& progress = warm.progress();
    progress.experience = levelExperience(9);
    progress.health -= 100;
    progress.inventory.keys = 2;
    progress.inventory.potions = {2, 4};
    progress.inventory.powerups[0] = {20.5f, 5, 2.25f, 1U, false};
    progress.relics.runes = 3;
    progress.relics.pendingRunes = 2;
    progress.relics.shards = 8;
    progress.relics.pendingShards = 8;
    progress.crystals[1] = 15;
    progress.lifetime = {36, 2, 875, 36.125, 8};
    const auto captured = CharacterProfile::capture(warm);
    REQUIRE(captured);
    const auto bytes = CharacterProfilePacket::encode(*captured);
    REQUIRE(bytes);
    const auto delivered = CharacterProfilePacket::decode(*bytes);
    REQUIRE(delivered);
    REQUIRE(*delivered == *captured);
    const auto cold = delivered->gameplayCopy();
    CHECK((cold == warm) == (change == 0));
    CHECK(cold.gold == warm.gold);
    CHECK(progress.gold == local.gold);
    progress.gold = warm.gold;
    CHECK(cold == warm);
    CHECK(cold.classes[0].experience == 0);
    CHECK(cold.classUnlock == 0);
    CHECK(cold.moviesSeen.empty());
    CHECK_FALSE(cold.gatewaysAnnounced);
}
}
