#pragma once
#include <filesystem>
#include <numbers>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"

#include "TestSupport.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Inventory.h"
#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/PowerupFlags.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/GatewayTower.h"
#include "game/scenes/PlayScene.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

[[maybe_unused]] constexpr f32 kScenePi = std::numbers::pi_v<f32>;

[[maybe_unused]] inline f32 sumnerBeamAlpha(const LevelWorld& world) {
    const auto& objects = world.layout().objects();
    for (usize i = 0; i < objects.size(); ++i) {
        if (objects[i].name == "L1XPLOWERLIGHTR") {
            return world.objectAlpha(i);
        }
    }
    FAIL("Sumner's authored beam is missing");
    return -1;
}

[[maybe_unused]] inline bool awaitingEntrance(const PlayScene& scene) {
    if (scene.spawning()) {
        return true;
    }
    for (s32 player = 0; player < PlayScene::kPlayerCount; ++player) {
        if (scene.animator(player) != nullptr && scene.animator(player)->entering()) {
            return true;
        }
    }
    return false;
}

[[maybe_unused]] inline std::filesystem::path unpackedRoot() {
    return test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
}

using test::backFromGarm;
using test::garmBeaten;
using test::GatewayTower;

[[maybe_unused]] constexpr usize kA5Elevator = 25;
[[maybe_unused]] constexpr f32 kA5ElevatorTravel = 23;

[[maybe_unused]] constexpr f32 kTimedArmor = 120;

[[maybe_unused]] inline f32 armorLeft(const PlayScene& scene) {
    const PowerupSlot* slot =
        scene.actor(0)->save().progress().inventory.powerup(powerup::kArmor, armor::kFireArmor);
    REQUIRE(slot != nullptr);
    return slot->strength;
}

}
