#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/File.h"

#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Portal.h"
#include "expansions/n64/level/LegendsN64CoinRoomStrategy.h"
#include "expansions/shared/level/LegendsItems.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("N64 coins name their character by native identity", "[legends][coin-room]") {
    CHECK_FALSE(LegendsN64CoinRoomStrategy::coinOf(0x1a0));
    CHECK_FALSE(LegendsN64CoinRoomStrategy::coinOf(0x1a6));
    constexpr std::array<s32, 5> kClasses{8, 9, 10, 11, 16};
    constexpr std::array<u16, 5> kMasks{0x001, 0x002, 0x004, 0x008, 0x100};
    for (u8 coin = 0; coin < 5; ++coin) {
        CHECK(LegendsN64CoinRoomStrategy::coinOf(0x1a1U + coin) == coin);
        CHECK(LegendsN64CoinRoomStrategy::classOf(coin) == kClasses[coin]);
        CHECK(LegendsN64CoinRoomStrategy::maskOf(coin) == kMasks[coin]);
    }
    CHECK(LegendsN64CoinRoomStrategy::classOf(5) == -1);
    CHECK(LegendsN64CoinRoomStrategy::maskOf(5) == 0);
}

TEST_CASE("An N64 coin room's silent clock has no lead and counts its level start",
          "[legends][coin-room]") {
    const LegendsN64CoinRoomStrategy room{0, 54, "tower2"};
    CHECK(room.challenge() ==
          ImportedChallenge{.rewardClass = 8, .duration = 54, .countsLevelStart = true});
    CHECK(room.unlockable() == 0x001);
    for (const s32 second : {0, 5, 8, 30}) {
        CHECK(room.cue(second).empty());
    }
    CHECK(room.exit() == "tower2");
    CHECK(room.openingVoice().empty());
}

TEST_CASE("An N64 coin goes to its taker below fifty and unlocks the character at fifty",
          "[legends][coin-room]") {
    LegendsN64CoinRoomStrategy room{3, 60, "tower2"};
    CharacterSave save;
    auto& coins = save.progress().legendsProgress(LegendsPlatform::N64).coins;
    coins[3] = 48;
    LegendsPickup coin;
    coin.coin = 3;
    auto first = coin;
    REQUIRE(takeLegendsPickup(first, LegendsPlatform::N64, save).took());
    CHECK(first.collected);
    const auto counted = room.take(first, 2, save);
    CHECK(counted.count == ImportedCoinCount{11, 49, 50});
    CHECK(counted.unlock == 0);
    CHECK(counted.sound == LegendsN64CoinRoomStrategy::kCoinSound);
    auto second = coin;
    REQUIRE(takeLegendsPickup(second, LegendsPlatform::N64, save).took());
    const auto unlocked = room.take(second, 2, save);
    CHECK(unlocked.count == ImportedCoinCount{11, 50, 50});
    CHECK(unlocked.unlock == 0x008);
    auto third = coin;
    CHECK(takeLegendsPickup(third, LegendsPlatform::N64, save).outcome ==
          ItemTaking::Outcome::AlreadyHeld);
    CHECK_FALSE(third.collected);
    CHECK(coins[3] == 50);
    LegendsPickup gold;
    gold.offer = {static_cast<s32>(ItemKind::Gold), 100};
    CHECK(room.take(gold, 2, save) == LegendsCoinTaking{});
    CHECK(save.progress().legendsProgress(LegendsPlatform::Dreamcast).coins[3] == 0);
}

TEST_CASE("An N64 coin room refuses its coin only to a character carrying fifty of it",
          "[legends][coin-room][carry-limit]") {
    const LegendsN64CoinRoomStrategy room{0, 54, "tower2"};
    CharacterSave save;
    save.character = kKnightClass;
    auto& coins = save.progress().legendsProgress(LegendsPlatform::N64).coins;
    LegendsPickup coin;
    coin.coin = 2;
    coins[2] = 49;
    CHECK_FALSE(room.refuses(coin, save));
    coins[2] = 50;
    CHECK(room.refuses(coin, save));
    LegendsPickup other;
    other.coin = 1;
    CHECK_FALSE(room.refuses(other, save));
    LegendsPickup gold;
    gold.offer = {static_cast<s32>(ItemKind::Gold), 100};
    CHECK_FALSE(room.refuses(gold, save));
    LegendsPickup unknown;
    unknown.coin = 5;
    CHECK_FALSE(room.refuses(unknown, save));
    CharacterSave nobody;
    nobody.character = -1;
    CHECK_FALSE(room.refuses(coin, nobody));
}

TEST_CASE("A character already holding fifty of a coin unlocks its class in any N64 coin room",
          "[legends][coin-room]") {
    const LegendsN64CoinRoomStrategy room{0, 54, "tower2"};
    CharacterSave save;
    auto& coins = save.progress().legendsProgress(LegendsPlatform::N64).coins;
    CHECK(room.held(save) == 0);
    coins[3] = 49;
    CHECK(room.held(save) == 0);
    coins[3] = 50;
    CHECK(room.held(save) == 0x008);
    coins[4] = 50;
    coins[0] = 50;
    CHECK(room.held(save) == 0x109);
    save.character = -1;
    CHECK(room.held(save) == 0);
    save.character = kClassCount;
    CHECK(room.held(save) == 0);
}

TEST_CASE("N64 coin rooms hold one character's coins and their level table's seconds",
          "[legends][coin-room][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/n64/extracted";
    if (!std::filesystem::is_regular_file(root / "_program/game.bin")) {
        SKIP("N64 Legends extraction is not installed");
    }
    const auto program = readFile(root / "_program/game.bin");
    struct Room {
        std::string_view map;
        s32 seconds;
        s32 rewardClass;
    };
    constexpr std::array<Room, 5> kRooms{{{"secret2", 60, 11},
                                          {"secret3", 47, 9},
                                          {"secret4", 54, 8},
                                          {"secret5", 113, 16},
                                          {"secret6", 106, 10}}};
    for (const auto& room : kRooms) {
        CAPTURE(room.map);
        CHECK(formats::legendsN64CoinRoomSeconds(program, room.map) == room.seconds);
        LegendsPickup coin;
        coin.coin = static_cast<u8>(
            std::ranges::find(LegendsN64CoinRoomStrategy::kClasses, room.rewardClass) -
            LegendsN64CoinRoomStrategy::kClasses.begin());
        const auto strategy = LegendsN64CoinRoomStrategy::of(program, room.map, std::array{coin});
        REQUIRE(strategy);
        CHECK(strategy->challenge().rewardClass == room.rewardClass);
        CHECK(strategy->challenge().duration == static_cast<f32>(room.seconds));
        CHECK(strategy->exit() == "tower2");
    }
    CHECK(formats::legendsN64CoinRoomSeconds(program, "secret1") == 43);
    CHECK_FALSE(formats::legendsN64CoinRoomSeconds(program, "castle1"));
    CHECK_FALSE(LegendsN64CoinRoomStrategy::of(program, "secret4", {}));
}
} // namespace
