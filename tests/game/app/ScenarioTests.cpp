
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/app/Scenario.h"
#include "game/bosses/LegendItems.h"
#include "game/characters/Inventory.h"
#include "game/characters/LevelRecord.h"
#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/PowerupFlags.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelWorld.h"
#include "game/level/TowerAccess.h"
#include "game/shop/ShopPurchase.h"
#include "game/tower/TowerGateways.h"
#include "game/tower/TowerWelcome.h"

namespace {

using namespace gdl;
using namespace gdl::game;

TEST_CASE("Mikey scenario carries an inactive decoy without altering a real save",
          "[scenario][mikey]") {
    const auto scenario =
        Scenario::load(test::dataDirectory().parent_path() / "tests/scenarios/level-g1-mikey.json");
    const auto party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    REQUIRE_FALSE(party.front().slot);
    CHECK(scenario.level == "G1");
    const auto& slot = party.front().save.progress().inventory.powerups.front();
    CHECK(slot.kind == 9);
    CHECK(slot.flags == 0x100000);
    CHECK(slot.strength == 120);
    CHECK_FALSE(slot.on);
}

TEST_CASE("a scenario asking for more health than the limit hands its member the limit",
          "[scenario][health-limit]") {
    const auto scenario = Scenario::fromJson(R"({"screen": "tower", "level": "H4",
        "party": [{"player": 0, "class": "WAR", "color": "BLU", "name": "TEST", "level": 99,
                   "health": 10400},
                  {"player": 1, "class": "VAL", "color": "RED", "name": "LOW", "level": 2,
                   "health": 640}]})");
    const auto party = scenario.partyMembers();
    REQUIRE(party.size() == 2);
    CHECK(party[0].save.health() == kHealthLimit);
    CHECK(party[1].save.health() == 640);
}

TEST_CASE("platform and Death statue scenarios load the affected level locations without saves",
          "[scenario][platform-contact][death]") {
    const auto root = test::dataDirectory().parent_path() / "tests/scenarios";
    const auto lift = Scenario::load(root / "level-g1-elevator.json");
    REQUIRE(lift.level == "G1");
    REQUIRE(lift.tower.position == Vec3{46.875f, 19.4f, -208.28125f});
    REQUIRE_FALSE(lift.partyMembers().front().slot);
    const auto statue = Scenario::load(root / "level-e1-death-statue.json");
    REQUIRE(statue.level == "E1");
    REQUIRE(statue.tower.position == Vec3{54.75f, 0.3f, 0});
    REQUIRE(statue.partyMembers().front().save.character == classIndexOf("JES").value());
    REQUIRE_FALSE(statue.partyMembers().front().slot);
    const auto pillar = Scenario::load(root / "level-f1-pillar.json");
    REQUIRE(pillar.level == "F1");
    REQUIRE(pillar.tower.position == Vec3{60.75f, 5.9f, 92.875f});
    REQUIRE_FALSE(pillar.partyMembers().front().slot);
}

TEST_CASE("Ice Camp railway scenario starts the reported class beside the early tunnel",
          "[scenario][ice-rail-ledge]") {
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-i2-railway-ledge.json");
    REQUIRE(scenario.level == "I2");
    CHECK(scenario.tower.position == Vec3{43.234375f, 28.8499f, 50.8984375f});
    const auto party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    CHECK(party.front().save.character == classIndexOf("KNI").value());
    CHECK_FALSE(party.front().slot);
}

TEST_CASE("fully unlocked tower scenario supplies a maxed green Knight without pending ceremonies",
          "[scenario][tower-access]") {
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/tower-fully-unlocked.json");
    const auto party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    const auto& save = party.front().save;
    CHECK(save.character == classIndexOf("KNI").value());
    CHECK(save.color == colorIndexOf("GRE").value());
    CHECK(experienceLevel(save.experience()) == 99);
    CHECK(save.progress().appearanceLevel() == 99);
    CHECK_FALSE(save.progress().promotionPending());
    CHECK(save.health() == 9999);
    CHECK(save.gold == 99999);
    const auto& inventory = save.progress().inventory;
    CHECK(inventory.keys == Inventory::kMostKeys);
    CHECK(inventory.potions == std::vector<s32>{1, 2, 3, 4, 1, 2, 3, 4, 0});
    REQUIRE(scenario.party.front().powerups.size() == Inventory::kPowerupSlots);
    for (usize slot = 0; slot < Inventory::kPowerupSlots; ++slot) {
        const auto& held = inventory.powerups[slot];
        CHECK(held == scenario.party.front().powerups[slot]);
        CHECK(held.held());
        CHECK_FALSE(held.on); // ready to select, without burning through the test inventory
    }
    for (s32 boss = 34; boss <= 42; ++boss) {
        CHECK(save.progress().relics.hasLegend(legendRealmOf(boss)));
    }
    CHECK_FALSE(party.front().slot.has_value());
    CHECK_FALSE(scenario.tower.welcome.value_or(true));
    CHECK(scenario.level.empty());
    CHECK(save.progress().relics.runeCount() == Relics::kRuneCount);
    CHECK(save.progress().relics.pendingRunes == 0);
    CHECK(save.progress().relics.pendingShards == 0);
    CHECK(save.progress().relics.pendingCeremonies == 0);
    CHECK(save.progress().relics.gargoylePieces == Relics::kGargoyleNeeded);
    const TowerAccess access(party);
    CHECK(access.liftsOpen());
    constexpr std::array<s32, 12> kLevelCounts = {0, 6, 6, 5, 5, 2, 2, 5, 4, 5, 6, 5};
    for (s32 realm = 1; realm <= 11; ++realm) {
        CAPTURE(realm);
        CHECK(access.worldOpen(realm));
        for (s32 gate = 0; gate < kLevelCounts[static_cast<usize>(realm)]; ++gate) {
            CHECK(access.portalOpen(realm, gate));
        }
    }
}

TEST_CASE("fully unlocked Knight reaches all four stat caps with the shipped class data",
          "[scenario][assets]") {
    const auto directory = test::assetOrSkip("PDATA/KNI.WAD").parent_path();
    ClassDataSet classes;
    REQUIRE(classes.load(directory));
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/tower-fully-unlocked.json");
    const auto party = scenario.partyMembers();
    const auto& save = party.front().save;
    const auto* stats = classes.stats(save.character);
    REQUIRE(stats != nullptr);
    const auto shown = displayStats(*stats, experienceLevel(save.experience()), save.progress());
    for (const s32 value : shown.values) {
        CHECK(value == kMaxStat);
    }
}

TEST_CASE("scenario bonuses and gargoyle collections are optional and bounded", "[scenario]") {
    const auto empty = Scenario::fromJson(R"({"party":[{}]})").partyMembers();
    CHECK(empty[0].save.progress().fightAdd == 0);
    CHECK(empty[0].save.progress().relics.gargoylePieces[0] == 0);
    for (const auto* invalid :
         {R"({"party":[{"statBonuses":{"strength":-1}}]})",
          R"({"party":[{"statBonuses":{"magic":1000}}]})", R"({"party":[{"gargoylePieces":[13]}]})",
          R"({"party":[{"gargoylePieces":[0,-1]}]})",
          R"({"party":[{"gargoylePieces":[0,0,0,0]}]})"}) {
        CHECK_THROWS_AS(Scenario::fromJson(invalid), FormatError);
    }
}

TEST_CASE("scenario participants cannot share input identities or persistent save slots",
          "[scenario][multiplayer]") {
    for (const auto* invalid :
         {R"({"party":[{"player":2},{"player":2}]})", R"({"party":[{"player":1},{}]})",
          R"({"party":[{"player":1,"slot":0},{"player":3,"slot":0}]})",
          R"({"screen":"shop","party":[{"slot":32},{"slot":32}]})"}) {
        CAPTURE(invalid);
        CHECK_THROWS_AS(Scenario::fromJson(invalid), FormatError);
    }
    const auto party = Scenario::fromJson(R"({"party":[
        {"player":3,"slot":0},{"player":1,"slot":32},
        {"player":0},{"player":2,"slot":-1}]})")
                           .partyMembers();
    REQUIRE(party.size() == 4);
    CHECK(party[0].player == 3);
    CHECK(party[0].slot == 0);
    CHECK(party[1].player == 1);
    CHECK(party[1].slot == 32);
    CHECK_FALSE(party[2].slot);
    CHECK_FALSE(party[3].slot);
}

TEST_CASE("shop visual scenarios open directly without changing saved characters",
          "[scenario][shop]") {
    const auto directory = test::dataDirectory().parent_path() / "tests/scenarios";
    const auto frames = Scenario::load(directory / "shop-frame-highlights.json");
    CHECK(frames.afterLevel);
    CHECK(frames.shopVisit == ShopVisit::Shop);
    const auto final = Scenario::load(directory / "final-stats.json");
    CHECK(final.afterLevel);
    CHECK(final.shopVisit == ShopVisit::FinalStats);
    const auto party = final.partyMembers();
    REQUIRE(party.size() == 2);
    CHECK_FALSE(party[0].slot.has_value());
    CHECK(party[0].save.progress().lifetime.enemiesKilled == 12345);
    CHECK(party[0].save.progress().lifetime.playSeconds == 93780);
    const auto completion = Scenario::load(directory / "after-garm-results.json");
    CHECK(completion.level == "H4");
    CHECK(completion.shopVisit == ShopVisit::Level);
    CHECK_THROWS_AS(Scenario::fromJson(R"({"screen":"shop","shopVisit":"bad","party":[{}]})"),
                    FormatError);
    CHECK_THROWS_AS(Scenario::fromJson(R"({"shopVisit":"shop","party":[{}]})"), FormatError);
    CHECK_THROWS_AS(Scenario::fromJson(R"({"party":[{"lifetime":{"playSeconds":-1}}]})"),
                    FormatError);
}

TEST_CASE("Chimera scenario preserves the authored stair entrance and camera ride",
          "[game][scenario][chimera]") {
    const auto file = test::dataDirectory().parent_path() / "tests/scenarios/level-a5-chimera.json";
    const auto scenario = Scenario::load(file);
    REQUIRE(scenario.level == "A5");
    REQUIRE(scenario.party.size() == 1);
    REQUIRE_FALSE(scenario.tower.position.has_value());
    REQUIRE_FALSE(scenario.afterLevel);
}

TEST_CASE("Lich scenario preserves the crypt entrance and camera ride", "[scenario][lich]") {
    const auto file = test::dataDirectory().parent_path() / "tests/scenarios/level-g5-lich.json";
    const auto scenario = Scenario::load(file);
    REQUIRE(scenario.level == "G5");
    REQUIRE_FALSE(scenario.tower.position.has_value());
    REQUIRE_FALSE(scenario.tower.yaw.has_value());
}

TEST_CASE("Desecrated Temple scenario starts an unsaved level 60 Jester at the entrance",
          "[game][scenario][desecrated-temple]") {
    const auto file =
        test::dataDirectory().parent_path() / "tests/scenarios/level-e1-desecrated-temple.json";
    const auto scenario = Scenario::load(file);
    REQUIRE(scenario.level == "E1");
    REQUIRE(scenario.party.size() == 1);
    const auto party = scenario.partyMembers();
    REQUIRE(party[0].save.character == classIndexOf("JES").value());
    REQUIRE(party[0].save.color == colorIndexOf("GRE").value());
    REQUIRE(experienceLevel(party[0].save.experience()) == 60);
    REQUIRE_FALSE(party[0].slot.has_value());
    REQUIRE_FALSE(scenario.tower.position.has_value());
    REQUIRE_FALSE(scenario.tower.yaw.has_value());
    REQUIRE_FALSE(scenario.afterLevel);
}

TEST_CASE("a scenario's beaten levels go into the record by their exit tags",
          "[game][scenario][tower-access]") {
    const auto file = test::dataDirectory().parent_path() / "tests/scenarios/tower-portals.json";
    const auto scenario = Scenario::load(file);
    REQUIRE(scenario.tower.arrivalWorld == 7);
    const auto party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    const LevelRecord& levels = party[0].save.progress().levels;
    REQUIRE(levels.hasBeaten(7, 0));
    REQUIRE_FALSE(levels.hasBeaten(7, 1));
    REQUIRE(party[0].save.progress().crystals[1] == 15);
    const auto parsed = Scenario::fromJson(
        R"({"party": [{"class": "WAR", "color": "RED", "beaten": ["b1", "B2", "k5"]}]})");
    const auto members = parsed.partyMembers();
    const LevelRecord& more = members[0].save.progress().levels;
    REQUIRE(more.hasBeaten(2, 0));
    REQUIRE(more.hasBeaten(2, 1));
    REQUIRE(more.hasBeaten(11, 4));
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"beaten": ["g0"]}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"beaten": ["z1"]}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"beaten": ["g10"]}]})"), FormatError);
}

TEST_CASE("mountain creature scenarios provide unsaved level 99 green knights",
          "[game][scenario][mountain-creatures]") {
    for (const auto* name : {"golem", "gargoyle"}) {
        const auto file = test::dataDirectory().parent_path() / "tests/scenarios" /
                          (std::string{"level-b5-mountain-"} + name + ".json");
        const auto scenario = Scenario::load(file);
        REQUIRE(scenario.level == "B5");
        REQUIRE(scenario.party.size() == 1);
        const auto party = scenario.partyMembers();
        REQUIRE(party[0].save.character == classIndexOf("KNI").value());
        REQUIRE(party[0].save.color == colorIndexOf("GRE").value());
        REQUIRE(experienceLevel(party[0].save.experience()) == 99);
        REQUIRE(party[0].save.health() == kHealthLimit); // the file asks for 10400
        REQUIRE_FALSE(party[0].slot.has_value());
        REQUIRE(scenario.tower.position.has_value());
        REQUIRE(scenario.tower.welcome == false);
    }
}

TEST_CASE("mountain creature scenario starts have walkable clearance near their placed enemy",
          "[game][scenario][mountain-creatures][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELB5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto ref = levels.byName("B5");
    REQUIRE(ref.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *ref));
    for (const auto* name : {"golem", "gargoyle"}) {
        const auto file = test::dataDirectory().parent_path() / "tests/scenarios" /
                          (std::string{"level-b5-mountain-"} + name + ".json");
        const auto scenario = Scenario::load(file);
        const auto position = *scenario.tower.position;
        const auto floor = world.collision().floorAt(position, 2, 6);
        INFO(name);
        REQUIRE(floor.has_value());
        INFO("floor height: " << floor->y);
        const auto resolved =
            world.collision().resolveWalls(position, 1.5f, floor->y + 0.1f, floor->y + 6);
        REQUIRE(glm::length(resolved - position) < 0.01f);
        bool found = false;
        for (const auto& instance : world.layout().itemInstances()) {
            if (instance.info < 0 || instance.minPlayers != 1) {
                continue;
            }
            const auto& info = world.layout().itemInfos()[static_cast<usize>(instance.info)];
            const std::string_view wanted = std::string_view{name} == "golem" ? "GOLEM" : "GAR";
            if (info.type == ItemInfo::kPlacedEnemy && info.name == wanted &&
                glm::length(instance.position - position) < 25) {
                found = true;
            }
        }
        REQUIRE(found);
    }
}

TEST_CASE("a shop scenario stages results without awarding their totals twice",
          "[game][scenario][shop]") {
    const auto scenario = Scenario::fromJson(R"({"screen":"shop","party":[
        {"player":3,"gold":5000,"results":{"gold":800,"kills":12,"experience":300}}]})");
    REQUIRE(scenario.afterLevel);
    REQUIRE(scenario.results.size() == 1);
    REQUIRE(scenario.results[0].player == 3);
    REQUIRE(scenario.results[0].totals[0] == 800);
    REQUIRE(scenario.partyMembers()[0].save.gold == 5000);
    REQUIRE(scenario.partyMembers()[0].save.experience() == 0);
}

TEST_CASE("a scenario can stage pending tower promotions", "[game][scenario][promotion]") {
    const auto scenario = Scenario::fromJson(R"({"party":[
        {"level":30,"promotedLevel":29},{"level":80,"promotedLevel":79}],"arrivalWorld":7})");
    REQUIRE(scenario.tower.arrivalWorld == 7);
    const auto party = scenario.partyMembers();
    REQUIRE(party[0].save.progress().appearanceLevel() == 29);
    REQUIRE(party[1].save.progress().appearanceLevel() == 79);
    REQUIRE(party[0].save.progress().promotionPending());
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party":[{"level":30,"promotedLevel":80}]})"),
                      FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party":[{"promotedLevel":0}]})"), FormatError);
}

TEST_CASE("a scenario can visit another game's map from the tower, as if back from a stage",
          "[game][scenario][visit]") {
    const auto scenario = Scenario::fromJson(R"({"party":[{"level":30,"promotedLevel":29}],
        "visit":{"map":"tower2","from":"castle1","obelisks":[0,1,2],"shards":[5]}})");
    REQUIRE(scenario.visit);
    CHECK(scenario.visit->map == "tower2");
    CHECK(scenario.visit->from == "castle1");
    CHECK(scenario.visit->obelisks == std::vector<s32>{0, 1, 2});
    CHECK(scenario.visit->shards == std::vector<s32>{5});
    CHECK(scenario.visit->runestones.empty());
    CHECK_FALSE(scenario.visit->ending);
    // A visit can also come back from its game's last stage, just won, holding its stones.
    const auto won = Scenario::fromJson(R"({"party":[{}],
        "visit":{"map":"tower2","from":"hell2","runestones":[0,12],"ending":true}})");
    REQUIRE(won.visit);
    CHECK(won.visit->ending);
    CHECK(won.visit->runestones == std::vector<s32>{0, 12});
    REQUIRE_THROWS_AS(
        Scenario::fromJson(R"({"party":[{}],"visit":{"map":"tower2","runestones":[64]}})"),
        FormatError);
    // The stage come back from and the relics held are optional; the map is not.
    const auto plain = Scenario::fromJson(R"({"party":[{}],"visit":{"map":"levelt1"}})");
    REQUIRE(plain.visit);
    CHECK(plain.visit->from.empty());
    CHECK(plain.visit->obelisks.empty());
    CHECK_FALSE(Scenario::fromJson(R"({"party":[{}]})").visit);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party":[{}],"visit":{}})"), FormatError);
    // A visit leaves from the tower: not from a level, nor from the shop.
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party":[{}],"level":"G1","visit":{"map":"tower2"}})"),
                      FormatError);
    REQUIRE_THROWS_AS(
        Scenario::fromJson(R"({"party":[{}],"screen":"shop","visit":{"map":"tower2"}})"),
        FormatError);
    REQUIRE_THROWS_AS(
        Scenario::fromJson(R"({"party":[{}],"visit":{"map":"tower2","obelisks":[64]}})"),
        FormatError);
    REQUIRE_THROWS_AS(
        Scenario::fromJson(R"({"party":[{}],"visit":{"map":"tower2","shards":[-1]}})"),
        FormatError);
}

TEST_CASE("the shipped tower-return scenarios each visit a tower as if back from a stage",
          "[game][scenario][visit]") {
    const auto root = test::dataDirectory().parent_path() / "tests/scenarios";
    usize found = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("legends-") || entry.path().extension() != ".json" ||
            (name.find("-promotion-") == std::string::npos &&
             name.find("-return-") == std::string::npos)) {
            continue;
        }
        CAPTURE(name);
        ++found;
        const Scenario scenario = Scenario::load(entry.path());
        REQUIRE(scenario.visit);
        CHECK((scenario.visit->map == "tower2" || scenario.visit->map == "levelt1"));
        CHECK_FALSE(scenario.visit->from.empty());
        const auto party = scenario.partyMembers();
        REQUIRE_FALSE(party.empty());
        // A promotion scenario's whole party is owed one; a plain return's is owed none.
        const bool promotion = name.find("-promotion-") != std::string::npos;
        for (const PartyMember& member : party) {
            CHECK(member.save.progress().promotionPending() == promotion);
        }
    }
    CHECK(found == 18);
}

TEST_CASE("the shipped N64 ending scenarios open on the last fight and on the Tower after it",
          "[game][scenario][visit]") {
    const auto root = test::dataDirectory().parent_path() / "tests/scenarios";
    const Scenario fight = Scenario::load(root / "legends-n64-skorne.json");
    REQUIRE(fight.visit);
    CHECK(fight.visit->map == "hell2");
    CHECK_FALSE(fight.visit->ending);
    // The character comes to the fight without the halo it is fought for.
    const auto fighter = fight.partyMembers();
    CHECK(fighter.front().save.progress().inventory.powerup(powerup::kArmor, armor::kAntiDeath) ==
          nullptr);

    const Scenario ending = Scenario::load(root / "legends-n64-ending.json");
    REQUIRE(ending.visit);
    CHECK(ending.visit->map == "tower2");
    CHECK(ending.visit->from == "hell2");
    CHECK(ending.visit->ending);
    CHECK(ending.visit->runestones.size() == 13);
    // It arrives wearing the halo the victory gave it, held for good.
    const auto winner = ending.partyMembers();
    const PowerupSlot* const halo =
        winner.front().save.progress().inventory.powerup(powerup::kArmor, armor::kAntiDeath);
    REQUIRE(halo != nullptr);
    CHECK(halo->strength < 0);
}

TEST_CASE("the shipped Dreamcast ending scenarios open on the last fight and on its ending",
          "[game][scenario][visit]") {
    const auto root = test::dataDirectory().parent_path() / "tests/scenarios";
    const Scenario fight = Scenario::load(root / "legends-dreamcast-skorne.json");
    REQUIRE(fight.visit);
    CHECK(fight.visit->map == "levelf2");
    CHECK(fight.visit->from.empty());
    CHECK_FALSE(fight.visit->ending);

    // The ending's movie plays before the Tower the party comes back to.
    const Scenario ending = Scenario::load(root / "legends-dreamcast-ending.json");
    REQUIRE(ending.visit);
    CHECK(ending.visit->map == "levelt1");
    CHECK(ending.visit->from == "levelf2");
    CHECK(ending.visit->ending);
    // The Underworld's shard, the sixth, is the one its Skorne's fall gives.
    CHECK(std::ranges::find(ending.visit->shards, 6) != ending.visit->shards.end());
}

TEST_CASE("a scenario describes a party, where it stands and whether it is welcomed",
          "[game][scenario]") {
    const Scenario scenario = Scenario::fromJson(R"({
  "screen": "tower",
  "party": [
    {"player": 2, "class": "val", "color": "red", "name": "Kim", "level": 3, "crystals": [0, 5],
     "gold": 120, "health": 250, "keys": 2, "slot": 5, "turbo": 45, "potions": [1, 4],
     "powerups": [{"kind": 5, "flags": 524288}, {"kind": 7, "charge": 2.5, "strength": 60, "active": false}],
     "legends": [7, 2]},
    {"class": "WAR"}
  ],
  "position": [19.3, -2, -60],
  "yaw": 1.5,
  "welcome": false,
  "level": "G1",
  "items": [{"name": "KEY", "position": [1, 2, 3]}, {"name": "HAM", "position": [4, 5, 6]}]
})");
    REQUIRE(scenario.level == "G1");
    REQUIRE(scenario.tower.items.size() == 2);
    REQUIRE(scenario.tower.items[0].name == "KEY");
    REQUIRE(scenario.tower.items[1].position == Vec3{4.0f, 5.0f, 6.0f});
    REQUIRE(scenario.party.size() == 2);
    REQUIRE(scenario.tower.position == Vec3{19.3f, -2.0f, -60.0f});
    REQUIRE(scenario.tower.yaw == 1.5f);
    REQUIRE(scenario.tower.welcome == false);
    const std::vector<PartyMember> members = scenario.partyMembers();
    REQUIRE(members.size() == 2);
    REQUIRE(members[0].player == 2);
    REQUIRE(members[0].save.name == "Kim");
    REQUIRE(members[0].save.character == classIndexOf("VAL").value());
    REQUIRE(members[0].save.color == colorIndexOf("RED").value());
    REQUIRE(members[0].save.experience() == levelExperience(3));
    REQUIRE(members[0].save.progress().crystals[1] == 5);
    REQUIRE(members[0].save.progress().crystals[0] == 0);
    REQUIRE(members[0].save.gold == 120);
    REQUIRE(members[0].save.health() == 250);
    REQUIRE(members[0].save.progress().inventory.keys == 2);
    REQUIRE(members[0].slot == std::optional<usize>{5}); // kept in a slot when it names one
    REQUIRE(members[0].turbo == 45.0f);
    REQUIRE(members[1].turbo == 0.0f);
    REQUIRE(members[0].save.progress().inventory.nextPotion() == 4);
    REQUIRE(members[0].save.progress().inventory.powerupCount() == 2);
    REQUIRE(members[0].save.progress().inventory.powerup(5, 0x80000)->strength == 30.0f);
    REQUIRE(members[0].save.progress().inventory.powerups[1].charge == 2.5f);
    REQUIRE_FALSE(members[0].save.progress().inventory.powerups[1].on);
    REQUIRE(members[0].save.progress().relics.hasLegend(7)); // the town's book, the mountain's axe
    REQUIRE(members[0].save.progress().relics.hasLegend(2));
    REQUIRE_FALSE(members[0].save.progress().relics.hasLegend(1));
    REQUIRE_FALSE(members[1].save.progress().relics.hasLegend(7));
    REQUIRE(members[1].save.progress().inventory == Inventory{});
    REQUIRE(members[1].save.health() == 500);
    // The second takes the defaults: the next player, yellow, level one, named TEST.
    REQUIRE(members[1].player == 1);
    REQUIRE_FALSE(members[1].slot.has_value());
    REQUIRE(members[1].save.name == "TEST");
    REQUIRE(members[1].save.color == 0);
    REQUIRE(members[1].save.experience() == 0);

    // Nothing but the party is needed.
    const Scenario bare = Scenario::fromJson(R"({"party": [{}]})");
    REQUIRE_FALSE(bare.tower.position.has_value());
    REQUIRE_FALSE(bare.tower.yaw.has_value());
    REQUIRE_FALSE(bare.tower.welcome.has_value());
    REQUIRE(bare.tower.items.empty());
    REQUIRE(bare.level.empty()); // the tower
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"keys": 12}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"legends": [0]}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"legends": [16]}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{}], "items": [{"name": "KEY"}]})"),
                      FormatError);
    REQUIRE(bare.partyMembers()[0].save.character == 0);
}

TEST_CASE("a scenario with an unknown class, colour, screen or no party is refused",
          "[game][scenario]") {
    REQUIRE_THROWS_AS(Scenario::fromJson("{nope"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": []})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"screen": "title", "party": [{}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"class": "XYZ"}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"color": "PINK"}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"player": 9}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"name": "TOOLONGNAME"}]})"), FormatError);
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{}], "position": [1, 2]})"), FormatError);
}

TEST_CASE("the gateways scenario brings a character back from Garm, owed Sumner's word",
          "[game][scenario][gateways]") {
    const auto scenario =
        Scenario::load(test::dataDirectory().parent_path() / "tests/scenarios/tower-gateways.json");
    // In the tower's hall, at its own entrance: the Battlefield's portal stands in a wing a
    // character without the gargoyles' pieces is shut into. No welcome is asked for.
    CHECK(scenario.level.empty());
    CHECK(scenario.tower.arrivalWorld == 0);
    CHECK_FALSE(scenario.tower.position.has_value());
    CHECK(scenario.tower.welcome == std::optional{false});
    const std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    const CharacterSave& save = party.front().save;
    // Garm's is the eleventh piece, the one his level awards; nothing waits for a ceremony.
    CHECK(LevelRef::orderOf(TowerAccess::kBattlefieldWorld) == 11);
    CHECK(beatenGarm(save));
    CHECK_FALSE(save.gatewaysAnnounced);
    CHECK(save.progress().relics.pendingShards == 0);
    CHECK(save.progress().relics.pendingRunes == 0);
    // So its arrival opens Sumner's scroll while one Legends tower is installed, and none
    // without one.
    test::FixedGateways gateways;
    gateways.offered = {{0, "a", false}, {1, "b", true}};
    CHECK(TowerWelcome::owesGateways(party, &gateways));
    gateways.offered[1].usable = false;
    CHECK_FALSE(TowerWelcome::owesGateways(party, &gateways));
    // A piece past Garm's is no shard.
    REQUIRE_THROWS_AS(Scenario::fromJson(R"({"party": [{"shards": [12]}]})"), FormatError);
}

TEST_CASE("a scenario loads from a file", "[game][scenario]") {
    const auto dir = test::scratchDirectory("scenario-file");
    writeTextFile(dir / "start.json", R"({"party": [{"class": "ARC", "name": "AB"}]})");
    const Scenario scenario = Scenario::load(dir / "start.json");
    REQUIRE(scenario.party[0].classCode == "ARC");
    REQUIRE_THROWS(Scenario::load(dir / "missing.json"));
}

TEST_CASE("every shipped scenario loads with a party", "[game][scenario]") {
    const auto root = test::dataDirectory().parent_path() / "tests/scenarios";
    usize found = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().extension() != ".json") {
            continue;
        }
        CAPTURE(entry.path().filename().string());
        ++found;
        const Scenario scenario = Scenario::load(entry.path());
        CHECK_FALSE(scenario.partyMembers().empty());
    }
    CHECK(found > 100);
}

constexpr std::string_view kTowerShopScenario = "tests/scenarios/netplay-tower-shop.json";
constexpr s32 kFirstStatRow = 5;
constexpr s32 kLastStatRow = 8;
constexpr s32 kStatRowVisits = 2;

TEST_CASE("the online Tower shop scenario stands a shopper with goods to sell in the base Tower",
          "[game][scenario][tower-shop]") {
    const Scenario scenario =
        Scenario::load(test::dataDirectory().parent_path() / kTowerShopScenario);
    CHECK(scenario.level.empty());
    CHECK_FALSE(scenario.afterLevel);
    CHECK_FALSE(scenario.visit.has_value());
    CHECK(scenario.tower.welcome == false);
    REQUIRE(scenario.tower.position.has_value());
    const auto party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    CHECK(party[0].player == 0);
    CHECK_FALSE(party[0].slot.has_value());
    const Inventory& inventory = party[0].save.progress().inventory;
    CHECK(inventory.keys > 0);
    CHECK_FALSE(inventory.potions.empty());
    CHECK(inventory.powerupCount() == 3);
    for (const PowerupSlot& slot : inventory.powerups) {
        if (slot.held()) {
            CHECK_FALSE(slot.on);
        }
    }
}

TEST_CASE("the online Tower shop scenario's shopper can buy stats twice over and sell each item",
          "[game][scenario][tower-shop][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    ShopCatalog catalog;
    REQUIRE(catalog.loadRoot(root));
    const Scenario scenario =
        Scenario::load(test::dataDirectory().parent_path() / kTowerShopScenario);
    const CharacterSave save = scenario.partyMembers().at(0).save;
    s32 statPrices = 0;
    s32 powerupsSold = 0;
    for (const ShopItem& item : catalog.items()) {
        if (item.type >= kFirstStatRow && item.type <= kLastStatRow) {
            statPrices += item.price;
        } else if (item.type != ShopItem::kKey && item.type != ShopItem::kPotion &&
                   sellableShopItem(item) && ownsShopItem(save, item)) {
            ++powerupsSold;
        }
    }
    CHECK(statPrices > 0);
    CHECK(save.gold >= kStatRowVisits * statPrices);
    CHECK(powerupsSold == save.progress().inventory.powerupCount());
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE(tower.load(device, root, LevelRef::tower()));
    const Vec3 position = *scenario.tower.position;
    const auto floor = tower.collision().floorAt(position, 2, 6);
    REQUIRE(floor.has_value());
    const auto resolved =
        tower.collision().resolveWalls(position, 1.5f, floor->y + 0.1f, floor->y + 6);
    CHECK(glm::length(resolved - position) < 0.01f);
}

} // namespace
