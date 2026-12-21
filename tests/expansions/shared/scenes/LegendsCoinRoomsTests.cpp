#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace {
using namespace gdl;
using namespace gdl::game;

std::filesystem::path roomDirectory(LegendsPlatform platform, std::string_view map) {
    const auto data = test::dataDirectory().parent_path();
    return platform == LegendsPlatform::N64
               ? data / "assets/n64/extracted/levels" / map
               : data / "assets/dreamcast/extracted/native/levels" / map;
}

formats::LegendsMap parseRoom(LegendsPlatform platform, const std::filesystem::path& directory) {
    const bool n64 = platform == LegendsPlatform::N64;
    const AssetLocator files{directory};
    const auto world = files.find(n64 ? "worlds.wad" : "worlds.rom");
    const auto models = files.find(n64 ? "objects.wad" : "objects.rom");
    REQUIRE(world);
    REQUIRE(models);
    const auto placements = files.find("ipr.rom");
    return n64 ? formats::LegendsMap::parseN64(readFile(*world), readFile(*models),
                                               placements ? readFile(*placements)
                                                          : std::vector<u8>{})
               : formats::LegendsMap::parseDreamcast(readFile(*world), readFile(*models));
}

struct Room {
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    std::unique_ptr<LegendsLevel> level;

    Room(LegendsPlatform platform, std::string_view name, s32 players = 1) {
        const auto directory = roomDirectory(platform, name);
        const auto characters = test::assetOrSkip("PLAYERS").parent_path();
        if (!std::filesystem::is_directory(directory)) {
            SKIP("Legends extraction unavailable");
        }
        map = parseRoom(platform, directory);
        auto adapter = LegendsSceneAdapter::load(device, platform, directory, map, players);
        level =
            std::make_unique<LegendsLevel>(device, map, std::move(adapter), directory, characters);
    }
};

usize coinsOf(const LegendsSceneAdapter& adapter, std::optional<u8> kind = std::nullopt) {
    return static_cast<usize>(std::ranges::count_if(adapter.pickups(), [&](const auto& pickup) {
        return pickup.coin.has_value() && (!kind || pickup.coin == kind);
    }));
}

TEST_CASE("Each N64 coin room holds one character's coins against its own clock",
          "[legends][coin-room][n64][assets]") {
    struct Expected {
        std::string_view map;
        u8 coin;
        usize coins;
        s32 seconds;
        s32 rewardClass;
    };
    constexpr std::array<Expected, 5> kRooms{{{"secret2", 3, 93, 60, 11},
                                              {"secret3", 1, 125, 47, 9},
                                              {"secret4", 0, 125, 54, 8},
                                              {"secret5", 4, 125, 113, 16},
                                              {"secret6", 2, 125, 106, 10}}};
    for (const auto& expected : kRooms) {
        CAPTURE(expected.map);
        const Room room(LegendsPlatform::N64, expected.map);
        CHECK(coinsOf(room.level->adapter()) == expected.coins);
        CHECK(coinsOf(room.level->adapter(), expected.coin) == expected.coins);
        CHECK(room.level->challenge() ==
              ImportedChallenge{.rewardClass = expected.rewardClass,
                                .duration = static_cast<f32>(expected.seconds),
                                .countsLevelStart = true});
        CHECK(room.level->mayUnlockClasses());
    }
    const Room castle(LegendsPlatform::N64, "castle1");
    CHECK_FALSE(castle.level->challenge());
    CHECK_FALSE(castle.level->mayUnlockClasses());
    CHECK(coinsOf(castle.level->adapter()) == 0);
}

TEST_CASE("Fifty Minotaur coins in one character's count unlock the Minotaur once",
          "[legends][coin-room][n64][assets]") {
    const Room room(LegendsPlatform::N64, "secret4");
    CharacterSave save;
    save.progress().legendsProgress(LegendsPlatform::N64).coins[0] = 49;
    PlayerActor actor;
    const auto& pickups = room.level->adapter().pickups();
    const auto first = std::ranges::find_if(
        pickups, [](const LegendsPickup& pickup) { return pickup.coin.has_value(); });
    REQUIRE(first != pickups.end());
    actor.spawn(0, save, nullptr, first->position, 0);
    std::array<PlayerActor*, 1> party{&actor};
    room.level->updateParty(party, 1.0f / 30, true);
    CHECK(actor.save().progress().legendsProgress(LegendsPlatform::N64).coins[0] == 50);
    const auto receipts = room.level->takePickups();
    REQUIRE(receipts.size() == 1);
    CHECK(receipts[0].coinCount == ImportedCoinCount{8, 50, 50});
    CHECK(receipts[0].taking.sound.empty());
    CHECK(room.level->takeClassUnlocks() == std::vector<ImportedClassUnlock>{{0, 0x001}});
    const auto second = std::ranges::find_if(pickups, [](const LegendsPickup& pickup) {
        return pickup.coin.has_value() && !pickup.collected;
    });
    REQUIRE(second != pickups.end());
    actor.place(second->position);
    room.level->updateParty(party, 1.0f / 30, true);
    CHECK_FALSE(second->collected);
    CHECK(room.level->takePickups().empty());
    CHECK(room.level->takeClassUnlocks().empty());
}

TEST_CASE("A character who already holds fifty coins unlocks their class on entering a coin room",
          "[legends][coin-room][n64][assets]") {
    const Room room(LegendsPlatform::N64, "secret4");
    CharacterSave save;
    save.progress().legendsProgress(LegendsPlatform::N64).coins[3] = 50;
    PlayerActor actor;
    actor.spawn(1, save, nullptr, Vec3{0, 0, 0}, 0);
    std::array<PlayerActor*, 1> party{&actor};
    room.level->updateParty(party, 1.0f / 30, true);
    CHECK(room.level->takeClassUnlocks() == std::vector<ImportedClassUnlock>{{1, 0x008}});
    room.level->updateParty(party, 1.0f / 30, true);
    CHECK(room.level->takeClassUnlocks().empty());
    const Room castle(LegendsPlatform::N64, "castle1");
    castle.level->updateParty(party, 1.0f / 30, true);
    CHECK(castle.level->takeClassUnlocks().empty());
}

TEST_CASE("Each Dreamcast coin room counts the gold placed for the party and unlocks no class",
          "[legends][coin-room][dreamcast][assets]") {
    struct Expected {
        std::string_view map;
        std::array<s32, 4> coins;
        s32 seconds;
    };
    constexpr std::array<Expected, 5> kRooms{{{"levels1", {23, 49, 74, 97}, 45},
                                              {"levels2", {23, 49, 74, 97}, 35},
                                              {"levels3", {23, 49, 74, 97}, 40},
                                              {"levels4", {23, 49, 74, 97}, 40},
                                              {"levels5", {23, 49, 75, 98}, 45}}};
    for (const auto& expected : kRooms) {
        for (s32 players = 1; players <= 4; ++players) {
            CAPTURE(expected.map, players);
            const Room room(LegendsPlatform::Dreamcast, expected.map, players);
            const auto challenge = room.level->challenge();
            REQUIRE(challenge);
            CHECK(challenge->rewardClass == -1);
            CHECK_FALSE(room.level->mayUnlockClasses());
            CHECK(challenge->duration == static_cast<f32>(expected.seconds) + .99f);
            CHECK_FALSE(challenge->countsLevelStart);
            const auto placed = std::ranges::count_if(
                room.level->adapter().pickups(), [](const LegendsPickup& pickup) {
                    return pickup.takenWhenFull &&
                           pickup.offer.kind == static_cast<s32>(ItemKind::Gold);
                });
            CHECK(placed == expected.coins[static_cast<usize>(players - 1)]);
        }
    }
}
} // namespace
