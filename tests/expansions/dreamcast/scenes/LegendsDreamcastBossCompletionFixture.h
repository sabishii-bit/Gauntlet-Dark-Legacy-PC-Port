#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/bosses/LegendsDreamcastBosses.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/config/GameConfig.h"
#include "game/enemies/LevelOpponents.h"
#include "game/enemies/ScriptedOpponents.h"
#include "game/level/BossKinds.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCameraFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

[[maybe_unused]] constexpr f32 kStep = 1.0f / 60;

[[maybe_unused]] inline std::filesystem::path nativeRootOrSkip() {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root / "levels/levelb6/worlds.rom")) {
        SKIP("Native Dreamcast boss arenas are not installed");
    }
    return root;
}

struct BossFixture {
    test::FakeRenderDevice device;
    std::shared_ptr<LegendsLevel> level;
    formats::LegendsMap map;

    explicit BossFixture(std::string_view name) {
        const auto directory = nativeRootOrSkip() / "levels" / name;
        const auto objects = readFile(directory / "objects.rom");
        map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), objects);
        map.textures =
            formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
        auto adapter =
            LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map, 2);
        level = std::make_shared<LegendsLevel>(device, map, std::move(adapter), directory,
                                               test::dataDirectory());
    }

    void step(std::span<PlayerActor*> players) {
        level->capturePresentation();
        level->update(kStep, false);
        level->updateParty(players, kStep, false);
    }
};

[[maybe_unused]] inline std::array<PartyMember, 3> bossParty() {
    std::array<PartyMember, 3> party;
    constexpr std::array<s32, 3> kSeats{0, 2, 3};
    for (usize i = 0; i < party.size(); ++i) {
        auto& member = party[i];
        member.player = kSeats[i];
        member.slot = 5 + i;
        member.save.name = "BOSS";
        member.save.character = static_cast<s32>(i);
        member.save.gold = 1000;

        for (auto& progress : member.save.classes) {
            progress.promotedLevel = 1;
        }
        member.save.progress().gold = member.save.gold;
        member.save.progress().health = 9000;
        member.save.progress().relics.runes = 0x123;
        member.save.progress().relics.shards = 0x42;
        member.save.progress().levels.recordBeaten(1, 2);
        auto& n64 = member.save.progress().legendsProgress(LegendsPlatform::N64);
        n64.shards = 0x20;
        n64.recordCompleted("mount6");
        auto& dc = member.save.progress().legendsProgress(LegendsPlatform::Dreamcast);
        dc.runestones = u64{1} << i;
        dc.obelisks = 0x38;
        dc.recordCompleted("levelb5");
        REQUIRE(CharacterSave::fromJson(member.save.toJson()) == member.save);
    }
    party[2].fallen = true;
    return party;
}

struct BossPlayers {
    std::array<PlayerActor, 4> actors;
    std::vector<PlayerActor*> standing;

    BossPlayers(std::span<const PartyMember> party, const Vec3& position) {
        for (const auto& member : party) {
            if (member.fallen) {
                continue;
            }
            auto& actor = actors[static_cast<usize>(member.player)];
            actor.spawn(member.player, member.save, nullptr,
                        position + Vec3{static_cast<f32>(member.player), 0, 8}, 0);
            standing.push_back(&actor);
        }
    }

    void store(std::span<PartyMember> party) const {
        for (auto& member : party) {
            if (!member.fallen) {
                member.save = actors[static_cast<usize>(member.player)].save();
            }
        }
    }
};

}
