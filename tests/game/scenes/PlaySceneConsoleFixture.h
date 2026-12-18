#pragma once
#include <array>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/ItemArchive.h"
#include "engine/assets/StringTable.h"
#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/math/PortableMath.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/characters/Inventory.h"
#include "game/characters/Progression.h"
#include "game/characters/Relics.h"
#include "game/characters/Vitality.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/console/NoclipMotion.h"
#include "game/critters/CombatantKind.h"
#include "game/critters/Critters.h"
#include "game/enemies/Generators.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/ExitPortals.h"
#include "game/level/SpawnedObjects.h"
#include "game/players/ItemPickup.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/InputCommand.h"
#include "game/scenes/ConsoleStage.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

[[maybe_unused]] constexpr f64 kStep = 1.0 / 60.0;
[[maybe_unused]] constexpr s32 kSeats = 2;
[[maybe_unused]] constexpr u8 kNobody = 3;
[[maybe_unused]] constexpr s32 kNearlyFull = std::numeric_limits<s32>::max() - 5;
[[maybe_unused]] constexpr s32 kLargestGrant = std::numeric_limits<s32>::max();
[[maybe_unused]] constexpr s32 kOverCap = 1000001;
[[maybe_unused]] constexpr f32 kChargeNearlyFull = 9999999.0f;
[[maybe_unused]] constexpr f32 kStrengthNearlyFull = 9999999.0f;
[[maybe_unused]] constexpr f32 kForGood = -1.0f;
[[maybe_unused]] constexpr s32 kDeathTicks = 600;
[[maybe_unused]] constexpr s32 kExitTicks = 1200;
[[maybe_unused]] constexpr usize kLongLine = ConsoleAction::kMaxLine + 10;
[[maybe_unused]] constexpr std::string_view kOnItsWay = "The party is already on its way.";
[[maybe_unused]] constexpr std::string_view kNoScene = "No active scene for that console command.";
[[maybe_unused]] constexpr std::string_view kLegendsOffline = "Legends maps are offline only.";
[[maybe_unused]] constexpr std::string_view kNotInParty = "That player is no longer in the party.";
[[maybe_unused]] constexpr std::string_view kOutOfRange =
    "Coordinates must be finite and within +/-1000000.";
[[maybe_unused]] constexpr std::string_view kOverGrant =
    "A console grant must be finite and no larger than 1000000.";

[[maybe_unused]] constexpr std::string_view kGetUsage =
    "get <item> [amount]   keys, potions, gold, health or a powerup\n"
    "get exp <points>      experience to add\n"
    "get level <level>     the level to be, 1 to 99\n"
    "get info [$SELECTED]  what the thing clicked in the view is\n"
    "list items names the items.";
[[maybe_unused]] constexpr std::string_view kGotoUsage =
    "goto <map> [x y z]            travels to a level, standing at a point when given\n"
    "goto x y z                    moves the party to that point here\n"
    "goto <legends map> [preview]  walks an installed Legends map, or flies through it\n"
    "goto n64|dreamcast <map>      the same, naming the map's platform\n"
    "goto back                     returns from a Legends map to the level left for it\n"
    "list maps names the levels and the Legends maps installed.";
[[maybe_unused]] constexpr std::string_view kSpawnUsage =
    "spawn <enemy> [tier] [count] [map]            so many of the swarm's kind, at a tier\n"
    "spawn generator <enemy>|special [tier] [map]  a generator breeding that kind, or the "
    "temple's or underworld's mixed brood\n"
    "spawn golem|general|gargoyle [form] [map]     a great one; a gargoyle's form is eagl, lion "
    "or serp\n"
    "spawn item <name>                             a pickup of this level, by its record\n"
    "spawn object <name> [map]                     a copy of a level's object\n"
    "A map (E2) brings the kind's voices, a great one's costume or the object from that level; "
    "list enemies, critters, items and objects name what there is.";

struct Fixture {
    std::filesystem::path root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    GameConfig config;
    LevelCatalog catalog;
    StringTable strings;
    f32 stopTimeTotal = 0;
    LevelWorld world;
    GameServices context;
    PlayScene scene;
    u64 tick = 0;

    explicit Fixture(std::string_view levelName,
                     const std::array<ConsoleCheats, PlayOptions::kSeats>& cheats = {}) {
        test::assetOrSkip(std::format("LEVELS/LEVEL{}/WORLDS.PS2", levelName));
        config.timing.tickRate = 60;
        REQUIRE(catalog.load(root));
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        const auto level =
            levelName == "L1" ? std::optional{LevelRef::tower()} : catalog.byName(levelName);
        REQUIRE(level);
        REQUIRE(world.load(device, root, *level));
        context.config = &config;
        context.levels = &catalog;
        context.strings = &strings;
        context.unpackedRoot = root;
        std::vector<PartyMember> party;
        for (s32 seat = 0; seat < kSeats; ++seat) {
            CharacterSave save;
            save.name = "TESTER";
            save.character = seat;
            save.color = seat;
            save.progress().health = 4000;
            save.progress().inventory.addKeys(9);
            save.progress().inventory.addPotions(seat + 1, 9);
            party.push_back({seat, save, static_cast<usize>(seat), false, 100});
        }
        PlayOptions options;
        options.welcome = false;
        options.consoleCheats = cheats;
        REQUIRE(
            scene.open(device, context, world, party, options, {.stopTimeTotal = &stopTimeTotal}));
        REQUIRE(scene.nativeAgreementDigest());
    }

    PlayScene::RecordedStep sharedStep(std::span<const ConsoleAction> actions = {},
                                       const PlayScene::Inputs& inputs = {}) {
        return scene.recordStep(1, ++tick, kStep, inputs, actions);
    }

    PlayScene::LocalStep offlineStep(std::span<const ConsoleAction> actions = {},
                                     const PlayScene::Inputs& inputs = {}) {
        return scene.step(kStep, inputs, actions);
    }

    PlayScene::RecordedStep sayStep(std::string line, u8 seat = 0) {
        const std::array actions{ConsoleAction{seat, std::move(line)}};
        auto result = sharedStep(actions);
        REQUIRE(result.consoleReplies.size() == 1);
        CHECK(result.consoleReplies.front().seat == seat);
        return result;
    }

    std::string say(std::string line, u8 seat = 0) {
        return sayStep(std::move(line), seat).consoleReplies.front().text;
    }

    PlayScene::LocalStep offlineSayStep(std::string line, u8 seat = 0) {
        const std::array actions{ConsoleAction{seat, std::move(line)}};
        auto result = offlineStep(actions);
        REQUIRE(result.replies.size() == 1);
        CHECK(result.replies.front().seat == seat);
        return result;
    }

    std::string offlineSay(std::string line, u8 seat = 0) {
        return offlineSayStep(std::move(line), seat).replies.front().text;
    }

    void emptyHands() {
        for (s32 seat = 0; seat < kSeats; ++seat) {
            edit(seat, [](auto& value) { value.progress().inventory = Inventory{}; });
        }
    }

    void edit(s32 seat, auto change) {
        auto value = save(seat);
        change(value);
        REQUIRE(scene.replaceSave(seat, value));
    }
    const CharacterSave& save(s32 seat) const {
        const auto* live = scene.liveSave(seat);
        REQUIRE(live != nullptr);
        return *live;
    }
};

[[maybe_unused]] inline void leave(Fixture& fixture, s32 seat) {
    PlayScene& scene = fixture.scene;
    REQUIRE(scene.kill(seat));
    for (s32 i = 0; i < kDeathTicks && !scene.status(seat).towerPrompt; ++i) {
        fixture.sharedStep();
    }
    REQUIRE(scene.status(seat).towerPrompt);
    PlayScene::Inputs quit{};
    quit[static_cast<usize>(seat)].menu.back = true;
    fixture.sharedStep({}, quit);
    REQUIRE(scene.runtime(seat)->departed);
}

[[maybe_unused]] inline std::vector<ConsoleAction> awayLines() {
    return {{0, "god"},        {0, "notarget"},       {0, "noclip"},
            {0, "get gold 1"}, {0, "spawn gru"},      {0, "suicide"},
            {0, "goto 1 2 3"}, {0, "unlock_tower"},   {0, "god x"},
            {0, "get"},        {0, "spawn"},          {0, "suicide x"},
            {0, "goto"},       {0, "unlock_tower x"}, {kNobody, "god"}};
}

[[maybe_unused]] inline void checkRefusedAway(std::span<const ConsoleAction> lines,
                                              std::span<const PlayScene::ConsoleReply> replies) {
    REQUIRE(replies.size() == lines.size());
    for (usize i = 0; i < lines.size(); ++i) {
        CAPTURE(lines[i].seat, lines[i].line);
        CHECK(replies[i].seat == lines[i].seat);
        CHECK(replies[i].text == (lines[i].seat == kNobody ? kNotInParty : kOnItsWay));
    }
}

}
