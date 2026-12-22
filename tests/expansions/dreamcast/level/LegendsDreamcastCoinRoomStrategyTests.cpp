#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "game/characters/Progression.h"
#include "game/players/ItemPickup.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct Row {
    std::string_view code;
    s32 flags = 0;
    s16 seconds = 0;
};

std::vector<u8> world(s32 id, std::span<const Row> rows) {
    const usize levels = 64;
    const usize directory = levels + rows.size() * 144;
    std::vector<u8> bytes(directory + 24);
    const auto word = [&](usize at, u32 value) {
        for (u32 byte = 0; byte < 4; ++byte) {
            bytes[at + byte] = static_cast<u8>(value >> (byte * 8));
        }
    };
    word(0, static_cast<u32>(directory));
    word(4, 2);
    word(8, static_cast<u32>(id));
    word(directory, 0x57524c44);
    word(directory + 4, 8);
    word(directory + 8, 1);
    word(directory + 12, 0x4c45564c);
    word(directory + 16, static_cast<u32>(levels));
    word(directory + 20, static_cast<u32>(rows.size()));
    for (usize i = 0; i < rows.size(); ++i) {
        const usize at = levels + i * 144;
        word(at, static_cast<u32>(rows[i].flags));
        bytes[at + 8] = static_cast<u8>(rows[i].code[0]);
        bytes[at + 9] = static_cast<u8>(rows[i].code[1]);
        bytes[at + 12] = static_cast<u8>(static_cast<u16>(rows[i].seconds));
        bytes[at + 13] = static_cast<u8>(static_cast<u16>(rows[i].seconds) >> 8U);
    }
    return bytes;
}

LegendsPickup gold(s32 amount) {
    LegendsPickup pickup;
    pickup.offer = {static_cast<s32>(ItemKind::Gold), amount};
    return pickup;
}

TEST_CASE("Dreamcast room coins sound by player and value", "[legends][coin-room][dreamcast]") {
    CHECK(LegendsDreamcastCoinRoomStrategy::pickupSound(0, 50) == 0x2f0000U);
    CHECK(LegendsDreamcastCoinRoomStrategy::pickupSound(0, 100) == 0x2f0001U);
    CHECK(LegendsDreamcastCoinRoomStrategy::pickupSound(0, 500) == 0x2f0002U);
    CHECK(LegendsDreamcastCoinRoomStrategy::pickupSound(2, 100) == 0x2f0007U);
    CHECK(LegendsDreamcastCoinRoomStrategy::pickupSound(3, 500) == 0x2f000bU);
    CHECK_FALSE(LegendsDreamcastCoinRoomStrategy::pickupSound(LegendsPortalVisitor::kSeats, 50));
    CHECK_FALSE(LegendsDreamcastCoinRoomStrategy::pickupSound(-1, 50));
    CHECK_FALSE(LegendsDreamcastCoinRoomStrategy::pickupSound(1, 30));
}

TEST_CASE("A Dreamcast room's clock runs its seconds and ticks as the Dreamcast's does",
          "[legends][coin-room][dreamcast]") {
    const LegendsDreamcastCoinRoomStrategy room{45, 23};
    CHECK(room.challenge() ==
          ImportedChallenge{.rewardClass = -1, .duration = 45.99f, .countsLevelStart = false});
    CHECK(room.cue(9) == std::vector<u32>{0x14});
    CHECK(room.cue(10) == std::vector<u32>{0x13});
    CHECK(room.cue(8) == std::vector<u32>{0x13, 0x10023});
    CHECK(room.cue(0) == std::vector<u32>{0x15});
    CHECK(room.cue(-1).empty());
    CHECK_FALSE(room.exit());
}

TEST_CASE("A Dreamcast room opens with its banner's voice, the Stun room's its own",
          "[legends][coin-room][dreamcast][opening-voice]") {
    CHECK(LegendsDreamcastCoinRoomStrategy{45, 23}.openingVoice() == "S_GRABGOLD");
    CHECK(LegendsDreamcastCoinRoomStrategy{35, 23, true}.openingVoice() == "S_SHOTSSTUN");
    LegendsDreamcastPortalPolicy policy;
    const std::array<Row, 2> secret{{{"S1", 4, 45}, {"S2", 5, 35}}};
    policy.addWorld(world(12, secret));
    REQUIRE(policy.find("levels1"));
    REQUIRE(policy.find("levels2"));
    CHECK_FALSE(policy.find("levels1")->stuns);
    CHECK(policy.find("levels2")->stuns);
    const std::array pickups{gold(50)};
    CHECK(LegendsDreamcastCoinRoomStrategy::of(*policy.find("levels1"), pickups)->openingVoice() ==
          LegendsDreamcastCoinRoomStrategy::kGrabGoldVoice);
    CHECK(LegendsDreamcastCoinRoomStrategy::of(*policy.find("levels2"), pickups)->openingVoice() ==
          LegendsDreamcastCoinRoomStrategy::kShotsStunVoice);
}

TEST_CASE("A Dreamcast room counts down the gold placed for the party and unlocks no class",
          "[legends][coin-room][dreamcast]") {
    LegendsDreamcastCoinRoomStrategy room{45, 3};
    CHECK(room.unlockable() == 0);
    CharacterSave taker;
    taker.progress().experience = levelExperience(kMaxLevel);
    CHECK(room.held(taker) == 0);
    LegendsPickup key;
    key.offer = {static_cast<s32>(ItemKind::Keys), 1};
    CHECK(room.take(key, 0, taker) == LegendsCoinTaking{});
    const auto first = room.take(gold(50), 1, taker);
    CHECK(first.count == ImportedCoinCount{-1, 1, 3});
    CHECK(first.unlock == 0);
    CHECK(first.sound == 0x2f0003U);
    CHECK(first.help.empty());
    const auto second = room.take(gold(100), 0, taker);
    CHECK(second.count == ImportedCoinCount{-1, 2, 3});
    CHECK(second.help.empty());
    const auto last = room.take(gold(500), 3, taker);
    CHECK(last.count == ImportedCoinCount{-1, 3, 3});
    CHECK(last.unlock == 0);
    CHECK(last.sound == 0x2f000bU);
    CHECK(last.help == LegendsDreamcastCoinRoomStrategy::kAllGoldText);
    CHECK(room.coinsLeft() == 0);
    CHECK(room.take(gold(50), 0, taker) == LegendsCoinTaking{});
    CHECK_FALSE(room.refuses(gold(50), taker));
}

TEST_CASE("Finding all of a Dreamcast room's gold says so in the Dreamcast's words",
          "[legends][coin-room][dreamcast][help-lines]") {
    StringTable text;
    REQUIRE(text.load(test::dataDirectory() / "text", "en"));
    REQUIRE(text.has(LegendsDreamcastCoinRoomStrategy::kAllGoldText));
    CHECK(text.get(LegendsDreamcastCoinRoomStrategy::kAllGoldText) ==
          "YOU HAVE FOUND ALL THE GOLD");
    CHECK(LegendsDreamcastCoinRoomStrategy::kAllGoldText.starts_with("legends.dreamcast."));
}

TEST_CASE("The all-the-gold line matches 1ST_READ.BIN's help 0x70",
          "[legends][coin-room][dreamcast][help-lines][assets]") {
    const auto path =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/1ST_READ.BIN";
    if (!std::filesystem::exists(path)) {
        SKIP("optional Dreamcast executable is not installed");
    }
    const std::vector<u8> image = readFile(path);
    constexpr u32 kBase = 0x8c010000;
    constexpr u32 kAllGold = 0x8c128ab8;
    std::string found;
    for (usize at = kAllGold - kBase; at < image.size() && image[at] != 0; ++at) {
        found.push_back(static_cast<char>(image[at]));
    }
    StringTable text;
    REQUIRE(text.load(test::dataDirectory() / "text", "en"));
    CHECK(text.get(LegendsDreamcastCoinRoomStrategy::kAllGoldText) == found);
}

TEST_CASE("A Dreamcast room takes its coins even with a full wallet",
          "[legends][coin-room][dreamcast]") {
    const LegendsDreamcastCoinRoomStrategy room{35, 2};
    auto coin = gold(500);
    LegendsPickup key;
    key.offer = {static_cast<s32>(ItemKind::Keys), 1};
    room.prepare(coin);
    room.prepare(key);
    CHECK(coin.takenWhenFull);
    CHECK_FALSE(key.takenWhenFull);
    CharacterSave save;
    save.gold = 99999;
    REQUIRE(goldCapacity(save) == 0);
    auto plain = gold(500);
    CHECK(takeLegendsPickup(plain, LegendsPlatform::Dreamcast, save).outcome ==
          ItemTaking::Outcome::GoldFull);
    CHECK_FALSE(plain.collected);
    const auto taken = takeLegendsPickup(coin, LegendsPlatform::Dreamcast, save);
    CHECK(taken.outcome == ItemTaking::Outcome::Taken);
    CHECK(taken.count == 500);
    CHECK(coin.collected);
    CHECK(save.gold == 99999);
}

TEST_CASE("A Dreamcast coin room comes from any secret-world stage with a timed record",
          "[legends][coin-room][dreamcast]") {
    LegendsDreamcastPortalPolicy policy;
    const std::array<Row, 3> secret{{{"S1", 4, 45}, {"S2", 5, 35}, {"S6", 4, 45}}};
    policy.addWorld(world(12, secret));
    const std::array<Row, 1> castle{{{"A1", 0, 99}}};
    policy.addWorld(world(1, castle));
    REQUIRE(policy.find("levels2"));
    CHECK(policy.find("levels2")->coinSeconds == 35);
    CHECK(policy.find("levels1")->coinSeconds == 45);
    CHECK_FALSE(policy.find("levela1")->coinSeconds);
    const std::array pickups{gold(50), gold(100), LegendsPickup{}};
    const auto room = LegendsDreamcastCoinRoomStrategy::of(*policy.find("levels2"), pickups);
    REQUIRE(room);
    CHECK(room->challenge().rewardClass == -1);
    CHECK(room->challenge().duration == 35.99f);
    CHECK(room->unlockable() == 0);
    CHECK(room->coinsLeft() == 2);
    const auto docks = LegendsDreamcastCoinRoomStrategy::of(*policy.find("levels6"), pickups);
    REQUIRE(docks);
    CHECK(docks->challenge().duration == 45.99f);
    CHECK_FALSE(LegendsDreamcastCoinRoomStrategy::of(*policy.find("levela1"), pickups));
}

TEST_CASE("The Dreamcast's five coin rooms keep their own seconds",
          "[legends][coin-room][dreamcast][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root / "worlddata/secret.wad")) {
        SKIP("Dreamcast Legends extraction is not installed");
    }
    LegendsDreamcastPortalPolicy policy;
    policy.addWorld(readFile(root / "worlddata/secret.wad"));
    constexpr std::array<std::pair<std::string_view, s32>, 5> kRooms{
        {{"levels1", 45}, {"levels2", 35}, {"levels3", 40}, {"levels4", 40}, {"levels5", 45}}};
    for (const auto& [map, seconds] : kRooms) {
        CAPTURE(map);
        const auto* stage = policy.find(map);
        REQUIRE(stage);
        CHECK(stage->world == 12);
        CHECK(stage->coinSeconds == seconds);
        CHECK(stage->stuns == (map == "levels2"));
    }
}
} // namespace
