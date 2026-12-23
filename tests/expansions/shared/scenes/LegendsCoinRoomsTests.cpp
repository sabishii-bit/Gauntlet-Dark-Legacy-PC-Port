#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/io/NativeStateDigest.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/n64/menu/LegendsDialogue.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/characters/Party.h"
#include "game/characters/Progression.h"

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

    Room(LegendsPlatform platform, std::string_view name, s32 players = 1,
         std::shared_ptr<LegendsAdviceState> advice = {}) {
        const auto directory = roomDirectory(platform, name);
        const auto characters = test::assetOrSkip("PLAYERS").parent_path();
        if (!std::filesystem::is_directory(directory)) {
            SKIP("Legends extraction unavailable");
        }
        map = parseRoom(platform, directory);
        auto adapter = LegendsSceneAdapter::load(device, platform, directory, map, players);
        level = std::make_unique<LegendsLevel>(device, map, std::move(adapter), directory,
                                               characters, std::move(advice));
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
    const auto refused = room.level->takePickups();
    REQUIRE(refused.size() == 1);
    CHECK_FALSE(refused[0].coinCount);
    CHECK(refused[0].scrollPages ==
          std::vector<std::string>{"You have all you can carry of this item"});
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

TEST_CASE("Legends rewind restores pickups, counts, unlocks and coin room audio",
          "[legends][coin-room][rollback][assets]") {
    const auto platform = GENERATE(LegendsPlatform::N64, LegendsPlatform::Dreamcast);
    const bool n64 = platform == LegendsPlatform::N64;
    const Room room(platform, n64 ? "secret4" : "levels1");
    auto& level = *room.level;
    level.setOnlineSimulation(true);
    level.setSoundRecording(true);
    if (!n64) {
        level.returnTo("levelb1");
    }
    const auto& pickups = level.adapter().pickups();
    const auto first = std::ranges::find_if(pickups, [n64](const LegendsPickup& pickup) {
        return n64 ? pickup.coin.has_value() : pickup.takenWhenFull;
    });
    REQUIRE(first != pickups.end());
    const Vec3 position = first->position;
    const auto digest = [&] {
        NativeStateDigest hash;
        REQUIRE(level.appendImportedDigest(hash));
        return hash.finish();
    };
    const auto collect = [&] {
        CharacterSave save;
        if (n64) {
            save.progress().legendsProgress(platform).coins[0] = 49;
        }
        PlayerActor actor;
        actor.spawn(0, save, nullptr, position, 0);
        std::array<PlayerActor*, 1> party{&actor};
        level.updateParty(party, 1.0f / 30, true);
        const auto receipts = level.takePickups();
        REQUIRE_FALSE(receipts.empty());
        REQUIRE(receipts.front().coinCount);
        CHECK(receipts.front().coinCount->count == (n64 ? 50 : 1));
        if (n64) {
            CHECK(level.takeClassUnlocks() == std::vector<ImportedClassUnlock>{{0, 1}});
        }
        return level.recordSounds(position);
    };
    std::shared_ptr<ImportedLevel::Memento> snapshot;
    level.saveLocal(snapshot);
    REQUIRE(snapshot);
    const auto initial = digest();
    const auto sounds = collect();
    REQUIRE(sounds);
    const auto collected = digest();
    CHECK(initial != collected);
    REQUIRE(level.endChallenge());
    REQUIRE(level.travelRequested());
    if (!n64) {
        CHECK(level.returnsFromCoinRoom());
    }
    REQUIRE(level.restoreLocal(*snapshot));
    CHECK_FALSE(level.travelRequested());
    CHECK(digest() == initial);
    const auto replay = collect();
    REQUIRE(replay);
    CHECK(sounds->matches(*replay));
    CHECK(digest() == collected);
}

TEST_CASE("A Dreamcast room's last coin says all the gold is found, once a room for a party",
          "[legends][coin-room][dreamcast][help-lines][assets]") {
    auto advice = std::make_shared<LegendsAdviceState>();
    // Construct the room outside Catch assertions: it can skip if data is absent.
    const auto collectAll = [&](std::string_view map, const std::vector<std::string>& expected) {
        const Room room(LegendsPlatform::Dreamcast, map, 1, advice);
        const CharacterSave save{};
        PlayerActor actor;
        actor.spawn(0, save, nullptr, Vec3{0}, 0);
        std::array<PlayerActor*, 1> party{&actor};
        std::vector<std::string> lines;
        const auto& pickups = room.level->adapter().pickups();
        for (const auto& pickup : pickups) {
            if (!pickup.takenWhenFull || pickup.collected) {
                continue;
            }
            actor.place(pickup.position);
            room.level->updateParty(party, 1.0f / 60, true);
            for (const auto& receipt : room.level->takePickups()) {
                CHECK((receipt.helpText.empty() || receipt.player == 0));
                if (!receipt.helpText.empty()) {
                    lines.push_back(receipt.helpText);
                }
            }
        }
        CHECK(std::ranges::all_of(pickups, [](const LegendsPickup& pickup) {
            return !pickup.takenWhenFull || pickup.collected;
        }));
        CHECK(lines == expected);
    };
    const std::vector<std::string> said{"legends.dreamcast.help.allGold"};
    collectAll("levels1", said);
    collectAll("levels1", {});
    collectAll("levels2", said);
    collectAll("levels1", said);
    *advice = {};
    collectAll("levels1", said);
}

TEST_CASE("A Dreamcast room's banner voice speaks once, as its level start ends",
          "[legends][coin-room][dreamcast][opening-voice][assets]") {
    const auto opening = [](std::string_view map, u32 call) {
        CAPTURE(map);
        const Room room(LegendsPlatform::Dreamcast, map);
        AudioMixer mixer{48000};
        SoundPlayer output{mixer};
        std::vector<SoundPlayer::Event> events;
        const SoundPlayer::Capture observe{&output,
                                           [&](const auto& event) { events.push_back(event); }};
        const auto spoken = [&] {
            return std::ranges::count_if(events, [&](const SoundPlayer::Event& event) {
                return event.bank == "dreamcast/announce" && event.call == call;
            });
        };
        CHECK(room.level->openingVoice().empty());
        room.level->playSounds(output, Vec3{0});
        CHECK(spoken() == 0);
        const CharacterSave save{};
        PlayerActor actor;
        actor.spawn(0, save, nullptr, Vec3{0}, 0);
        std::array<PlayerActor*, 1> party{&actor};
        room.level->updateParty(party, 1.0f / 60, true);
        CHECK_FALSE(room.level->openingVoice().empty());
        room.level->playSounds(output, Vec3{0});
        CHECK(spoken() == 1);
        CHECK(room.level->openingVoice().empty());
        room.level->updateParty(party, 1.0f / 60, true);
        room.level->playSounds(output, Vec3{0});
        CHECK(spoken() == 1);
        room.level->stopSounds();
    };
    opening("levels1", 0x60);
    opening("levels2", 0x4d);
    const Room castle(LegendsPlatform::Dreamcast, "levela1");
    const CharacterSave save{};
    PlayerActor actor;
    actor.spawn(0, save, nullptr, Vec3{0}, 0);
    std::array<PlayerActor*, 1> party{&actor};
    castle.level->updateParty(party, 1.0f / 60, true);
    CHECK(castle.level->openingVoice().empty());
}

TEST_CASE("An N64 character carrying fifty of a room's coins is told so, at most every five "
          "seconds of play",
          "[legends][coin-room][n64][carry-limit][assets]") {
    const Room room(LegendsPlatform::N64, "secret4");
    CharacterSave save;
    save.color = 2;
    save.progress().legendsProgress(LegendsPlatform::N64).coins[0] = 50;
    const auto& pickups = room.level->adapter().pickups();
    const auto coin = std::ranges::find_if(
        pickups, [](const LegendsPickup& pickup) { return pickup.coin.has_value(); });
    REQUIRE(coin != pickups.end());
    PlayerActor actor;
    actor.spawn(0, save, nullptr, coin->position, 0);
    std::array<PlayerActor*, 1> party{&actor};
    room.level->updateParty(party, 1.0f / 30, true);
    CHECK_FALSE(coin->collected);
    const auto told = room.level->takePickups();
    REQUIRE(told.size() == 1);
    CHECK(told[0].player == 0);
    CHECK(told[0].scrollPages ==
          std::vector<std::string>{"You have all you can carry of this item"});
    CHECK_FALSE(told[0].scrollKeys);
    CHECK(told[0].scrollStyle == LegendsDialogue::advice(2));
    room.level->updateParty(party, 4.9f, true);
    CHECK(room.level->takePickups().empty());
    room.level->updateParty(party, .2f, true);
    CHECK(room.level->takePickups().size() == 1);
    actor.place(Vec3{1e4f, 0, 1e4f});
    room.level->updateParty(party, 6, true);
    CHECK(room.level->takePickups().empty());
}

TEST_CASE("An N64 level never unlocks a class by the Dreamcast's level 25",
          "[legends][coin-room][n64][secret-classes]") {
    const auto missing = test::scratchDirectory("legends-n64-secret-classes");
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    formats::LegendsMapObject object;
    object.mesh.vertices = {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 0, 1}}};
    object.mesh.parts.push_back({0, 0, {0, 1, 2}});
    map.objects.push_back(std::move(object));
    LegendsLevel level(device, map, std::make_unique<LegendsSceneAdapter>(),
                       missing / "levels/castle1", missing);
    REQUIRE(level.platform() == LegendsPlatform::N64);
    CharacterSave warrior;
    warrior.character = kWarriorClass;
    warrior.progress().experience = levelExperience(kMaxLevel);
    const std::array members{PartyMember{0, warrior}};
    level.initializeParty(members, 0);
    CHECK_FALSE(level.mayUnlockClasses());
    PlayerActor actor;
    actor.spawn(0, warrior, nullptr, Vec3{0}, 0);
    std::array<PlayerActor*, 1> party{&actor};
    level.updateParty(party, 1.0f / 60, false);
    CHECK(level.takeClassUnlocks().empty());
}

TEST_CASE(
    "A Dreamcast level unlocks a starting class's partner once its character reaches level 25",
    "[legends][coin-room][dreamcast][secret-classes][assets]") {
    const Room room(LegendsPlatform::Dreamcast, "levela1", 2);
    CharacterSave warrior;
    warrior.character = kWarriorClass;
    warrior.progress().experience = levelExperience(25);
    CharacterSave valkyrie;
    valkyrie.character = kValkyrieClass;
    valkyrie.progress().experience = levelExperience(25) - 1;
    const std::array members{PartyMember{0, warrior}, PartyMember{1, valkyrie}};
    room.level->initializeParty(members, 0x001);
    CHECK(room.level->mayUnlockClasses());
    const Vec3 start = room.map.starts.empty() ? Vec3{0} : room.map.starts.front().position;
    PlayerActor first;
    PlayerActor second;
    first.spawn(0, warrior, nullptr, start, 0);
    second.spawn(1, valkyrie, nullptr, start, 0);
    std::array<PlayerActor*, 2> party{&first, &second};
    room.level->updateParty(party, 1.0f / 60, false);
    CHECK(room.level->takeClassUnlocks() ==
          std::vector<ImportedClassUnlock>{{.player = 0, .mask = 0x001}});
    room.level->updateParty(party, 1.0f / 60, false);
    CHECK(room.level->takeClassUnlocks().empty());
    second.save().progress().experience += 1;
    room.level->updateParty(party, 1.0f / 60, false);
    CHECK(room.level->takeClassUnlocks() ==
          std::vector<ImportedClassUnlock>{{.player = 1, .mask = 0x002}});
    CHECK_FALSE(room.level->mayUnlockClasses());
}

TEST_CASE("A Dreamcast coin room unlocks a class only by a member's level 25",
          "[legends][coin-room][dreamcast][secret-classes][assets]") {
    const Room room(LegendsPlatform::Dreamcast, "levels1");
    CharacterSave archer;
    archer.character = kArcherClass;
    archer.progress().experience = levelExperience(40);
    const std::array members{PartyMember{0, archer}};
    room.level->initializeParty(members, 0x008);
    CHECK_FALSE(room.level->mayUnlockClasses());
    room.level->initializeParty(members, 0);
    CHECK(room.level->mayUnlockClasses());
    PlayerActor actor;
    actor.spawn(0, archer, nullptr, Vec3{0}, 0);
    std::array<PlayerActor*, 1> party{&actor};
    room.level->updateParty(party, 1.0f / 60, false);
    CHECK(room.level->takeClassUnlocks() ==
          std::vector<ImportedClassUnlock>{{.player = 0, .mask = 0x008}});
}
} // namespace
