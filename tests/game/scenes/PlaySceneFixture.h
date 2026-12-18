#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/ModelSet.h"
#include "engine/assets/StringTable.h"
#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/ui/Canvas.h"
#include "engine/world/SelectionHighlight.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/app/Scenario.h"
#include "game/bosses/BossSequence.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/characters/Inventory.h"
#include "game/characters/Party.h"
#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/critters/Critters.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyAnimator.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/EnemyMissiles.h"
#include "game/enemies/Generators.h"
#include "game/hud/ChallengeHud.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelTriggers.h"
#include "game/level/LevelWorld.h"
#include "game/level/TowerAccess.h"
#include "game/players/ComboMove.h"
#include "game/players/PlayerControls.h"
#include "game/players/PowerupEffects.h"
#include "game/players/TurboMeter.h"
#include "game/scenes/GatewayTower.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/SceneSelection.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/tower/LevelBeaten.h"
#include "game/widgets/ScrollBox.h"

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
