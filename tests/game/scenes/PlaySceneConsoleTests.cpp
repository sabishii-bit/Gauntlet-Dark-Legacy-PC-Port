#include <memory>
#include <set>

#include "engine/assets/ItemArchive.h"
#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"
#include "engine/math/Math.h"

#include "OpponentsSeam.h"
#include "PlaySceneConsoleFixture.h"
#include "game/characters/Relics.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/critters/CombatantKind.h"
#include "game/critters/Critters.h"
#include "game/enemies/Generators.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/SpawnedObjects.h"
#include "game/players/PlayerActor.h"
#include "game/scenes/play/PlayPartyFacade.h"

TEST_CASE("every shared verb answers with its words today", "[native-console][assets]") {
    test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2");
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    PlayScene::LocalSnapshot opened;
    REQUIRE(scene.saveLocal(opened));
    const auto reopen = [&] { REQUIRE(scene.restoreLocal(opened)); };

    CHECK(fixture->say("god") == "god on");
    CHECK(scene.cheats(0).god);
    CHECK_FALSE(scene.cheats(1).god);
    CHECK(fixture->say("god x") == "This command toggles without arguments.");
    CHECK(scene.cheats(0).god);
    CHECK(fixture->say("god") == "god off");
    CHECK_FALSE(scene.cheats(0).god);
    CHECK(fixture->say("notarget", 1) == "notarget on");
    CHECK(scene.cheats(1).noTarget);
    CHECK(fixture->say("notarget x", 1) == "This command toggles without arguments.");
    CHECK(fixture->say("notarget", 1) == "notarget off");
    CHECK_FALSE(scene.cheats(1).noTarget);
    CHECK(fixture->say("noclip", 1) == "noclip on");
    CHECK(scene.cheats(1).noclip);
    CHECK(scene.runtime(1)->ghost);
    CHECK(fixture->say("noclip x", 1) == "This command toggles without arguments.");
    CHECK(fixture->say("noclip", 1) == "noclip off");
    CHECK_FALSE(scene.cheats(1).noclip);
    CHECK_FALSE(scene.runtime(1)->ghost);

    const s32 gold = fixture->save(0).gold;
    const s32 otherGold = fixture->save(1).gold;
    CHECK(fixture->say("get gold 37") == "Got 37 gold");
    CHECK(fixture->save(0).gold == gold + 37);
    CHECK(fixture->save(1).gold == otherGold);
    const s32 experience = fixture->save(1).experience();
    CHECK(fixture->say("get exp 10", 1) == "10 experience: level 1");
    CHECK(fixture->save(1).experience() > experience);
    CHECK(fixture->say("get level 5", 1) == "Level 5");
    CHECK(fixture->save(1).experience() == levelExperience(5));
    CHECK(fixture->say("get") == kGetUsage);
    CHECK(fixture->say("get exp 0") == "get exp <points>: how much to add");
    CHECK(fixture->say("get level 100") == "get level <level>: 1 to 99");
    CHECK(fixture->say("get banana") == "No item named banana; list items names them");
    CHECK(fixture->say("get potion purple") ==
          "No potion kind named purple; fire, electric, lightning or acid");
    CHECK(fixture->say("get levitate 0") ==
          "get levitate [seconds]: how long for; under nought for good");
    CHECK(fixture->say("get gold 1000001") ==
          "A console grant must be finite and no larger than 1000000.");
    CHECK(fixture->say("get levitate nan") ==
          "A console grant must be finite and no larger than 1000000.");
    CHECK(fixture->say("get levitate 1000001") ==
          "A console grant must be finite and no larger than 1000000.");
    CHECK(fixture->save(0).gold == gold + 37);

    CHECK(fixture->say("get info") == kNoScene);
    fixture->edit(0, [](auto& value) { value.progress().experience = kNearlyFull; });
    CHECK(fixture->say("get exp 1000000") ==
          "That experience grant would exceed the character's counter.");
    CHECK(fixture->save(0).experience() == kNearlyFull);
    reopen();
    fixture->edit(0, [](auto& value) { value.gold = kNearlyFull; });
    CHECK(fixture->say("get gold 37") == "That item grant would exceed the character's counter.");
    CHECK(fixture->save(0).gold == kNearlyFull);
    reopen();
    fixture->edit(0, [](auto& value) { value.progress().health = kNearlyFull; });
    CHECK(fixture->say("get health 37") == "That item grant would exceed the character's counter.");

    CHECK(fixture->save(0).progress().health == kHealthLimit);
    reopen();
    fixture->edit(0, [](auto& value) {
        value.progress().inventory.powerups.front() = {.strength = kForGood,
                                                       .kind = powerup::kWeapon,
                                                       .charge = kChargeNearlyFull,
                                                       .flags = damage::kSuperShot};
    });
    CHECK(fixture->say("get supershot 10") ==
          "That item grant would exceed the powerup's counter.");
    CHECK(fixture->save(0).progress().inventory.powerups.front().charge == kChargeNearlyFull);
    reopen();
    fixture->edit(0, [](auto& value) { value.progress().lifetime.goldFound = kNearlyFull; });
    CHECK(fixture->say("get gold 37") == "That item grant would exceed the character's counter.");
    CHECK(fixture->save(0).gold == gold);
    reopen();
    fixture->edit(0, [](auto& value) {
        value.progress().inventory.powerups.front() = {.strength = kStrengthNearlyFull,
                                                       .kind = powerup::kSpecial,
                                                       .flags = powerup::kLevitation};
    });
    CHECK(fixture->say("get levitate 10") == "That item grant would exceed the powerup's counter.");
    CHECK(fixture->save(0).progress().inventory.powerups.front().strength == kStrengthNearlyFull);
    reopen();
    CHECK(fixture->save(0).gold == gold);

    CHECK(fixture->say("suicide x") == "suicide takes no arguments.");
    CHECK_FALSE(scene.roster().fallen(0));
    CHECK(fixture->say("suicide") == "2 fallen");
    CHECK(scene.roster().fallen(0));
    CHECK(scene.roster().fallen(1));
    CHECK(fixture->say("suicide", 1) == "0 fallen");
    CHECK(fixture->say("goto 1 2 3") == "Nobody is standing.");
    reopen();

    CHECK(fixture->say("goto 1 2 3") == "Moved the party.");
    CHECK(scene.actor(0)->position().x == Catch::Approx(1.0f));
    CHECK(scene.actor(0)->position().z == Catch::Approx(3.0f));
    CHECK(scene.actor(1)->position().x == Catch::Approx(1.0f + PlayScene::kSpawnSpacing));
    CHECK(scene.actor(1)->position().z == Catch::Approx(3.0f));
    CHECK(fixture->say("goto nan 0 0") == "Coordinates must be finite and within +/-1000000.");
    CHECK(fixture->say("goto 0 1e7 0") == "Coordinates must be finite and within +/-1000000.");
    CHECK(fixture->say("goto Z9") == "No map named Z9");

    CHECK(fixture->say("goto ZZ9") == "Legends map ZZ9 is not available in this room.");
    CHECK(fixture->say("goto tower2") == "Legends map tower2 is not available in this room.");
    CHECK(fixture->say("goto back") == "The party is not visiting a Legends map.");
    CHECK(fixture->say("goto n64 castle1 preview") == kLegendsOffline);
    CHECK(fixture->say("goto dc ../levelt1") == kLegendsOffline);
    CHECK(fixture->say("goto") == kGotoUsage);
    CHECK(fixture->say("goto 1 2") == kGotoUsage);
    CHECK_FALSE(scene.consoleTravelRequest());
    const auto g1 = fixture->catalog.byName("G1");
    REQUIRE(g1);
    const auto toG1 = fixture->sayStep("goto G1");
    CHECK(toG1.consoleReplies.front().text == "Going to G1 (Fields)");
    CHECK(toG1.outcome == PlayOutcome::Travel);
    CHECK(scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{*g1, std::nullopt, std::nullopt});
    CHECK(scene.destination() == *g1);
    CHECK_FALSE(scene.secretTravel());
    reopen();
    const auto toPoint = fixture->sayStep("goto g1 4 5 6");
    CHECK(toPoint.consoleReplies.front().text == "Going to G1 (Fields)");
    CHECK(scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{*g1, Vec3{4, 5, 6}, std::nullopt});
    reopen();
    const auto toTower = fixture->sayStep("goto tower");
    CHECK(toTower.consoleReplies.front().text == "Going to L1 (Tower)");
    CHECK(scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{LevelRef::tower(), std::nullopt, std::nullopt});
    CHECK_FALSE(scene.secretTravel());
    reopen();
    const auto s1 = fixture->catalog.byName("S1");
    REQUIRE(s1);
    const Vec3 asked = scene.actor(1)->position();
    const Vec3 beside = scene.actor(0)->position();

    REQUIRE((asked.x != beside.x || asked.z != beside.z));
    const auto toS1 = fixture->sayStep("goto S1", 1);
    CHECK(toS1.consoleReplies.front().text == "Going to S1 (Lab)");
    CHECK(scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{*s1, std::nullopt, std::nullopt});
    CHECK(scene.secretTravel());

    scene.resumeFromChallenge(scene.party());
    CHECK(scene.actor(0)->position().x == Catch::Approx(asked.x));
    CHECK(scene.actor(0)->position().z == Catch::Approx(asked.z));
    reopen();

    CHECK(fixture->say("unlock_tower x") == "unlock_tower takes no arguments.");
    CHECK(fixture->save(0).progress().relics.runeCount() == 0);
    const auto unlocked = fixture->sayStep("unlock_tower");
    CHECK(unlocked.consoleReplies.front().text == "The tower stands open to the party.");
    CHECK(unlocked.outcome == PlayOutcome::Running);
    CHECK_FALSE(scene.consoleTravelRequest());
    for (s32 seat = 0; seat < kSeats; ++seat) {
        CHECK(fixture->save(seat).progress().relics.runeCount() == Relics::kRuneCount);
    }
    reopen();

    leave(*fixture, 1);
    CHECK(fixture->say("unlock_tower") == "The tower stands open to the party.");
    CHECK(fixture->save(0).progress().relics.runeCount() == Relics::kRuneCount);
    CHECK(fixture->save(1).progress().relics.runeCount() == 0);
    CHECK(fixture->say("god", 1) == "god on");
    reopen();

    CHECK(fixture->say("god", kNobody) == kNotInParty);
    CHECK_FALSE(scene.cheats(kNobody).god);
    CHECK(fixture->say("god", 4) == kNoScene);
    CHECK(fixture->say("god" + std::string(ConsoleAction::kMaxLine - 2, ' ')) == kNoScene);
    CHECK_FALSE(scene.cheats(0).god);

    CHECK(fixture->say("spawn") == kSpawnUsage);
    CHECK(fixture->say("spawn grunt 1 ZZ9") == kSpawnUsage);
    CHECK(fixture->say("spawn gru 1 ZZ9") == "No map named ZZ9");
    CHECK(fixture->say("spawn gru 4") == "A tier is 1 to 3");
    CHECK(fixture->say("spawn gru 1 21") == "A count is 1 to 20");
    CHECK(fixture->say("spawn enemy zz") == "No enemy kind named ZZ; list enemies names them");
    CHECK(fixture->say("spawn critter dragon") == "A critter is a golem, a general or a gargoyle");
    CHECK(fixture->say("spawn gargoyle eagl x y") ==
          "A gargoyle is an eagl, a lion or a serp, then a map at most");

    const auto roster = [&scene] {
        const LevelInfo* now = scene.opponents().levelNow();
        REQUIRE(now != nullptr);
        return now->enemies.size();
    };
    const usize enemies = scene.enemies().count();
    const usize own = roster();
    CHECK(fixture->say("spawn gru 2 3") == "Spawned 3 GRU at tier 2");
    CHECK(scene.enemies().count() == enemies + 3);
    CHECK(roster() == own);
    CHECK(fixture->say("spawn enemy gru 2 2 G1") == "Spawned 2 GRU at tier 2");
    CHECK(scene.enemies().count() == enemies + 5);
    const std::vector<ConsoleAction> swarm(5, ConsoleAction{0, "spawn gru 1 20"});
    const auto crowded = fixture->sharedStep(swarm);
    REQUIRE(crowded.consoleReplies.size() == swarm.size());
    CHECK(crowded.consoleReplies.front().text.starts_with("Spawned "));
    CHECK(crowded.consoleReplies.back().text == "Spawned 0 GRU at tier 1");
    CHECK(scene.enemies().count() == static_cast<usize>(scene.enemies().most()));

    const usize crowdedRoster = roster();
    CHECK(fixture->say("spawn gru 1 1 E1") == "Spawned 0 GRU at tier 1");
    CHECK(roster() == crowdedRoster);
    reopen();
    const usize openedRoster = roster();
    CHECK(fixture->say("spawn gru 1 1 E1") == "Spawned 1 GRU at tier 1");
    CHECK(roster() > openedRoster);
    reopen();

    const auto golemCostumes = [&scene] {
        std::set<const ItemArchive*> costumes;
        for (s32 id = 0; id < Critters::kMost; ++id) {
            const ItemArchive* costume = test::OpponentsSeam(scene).critterArchive(id);
            if (costume != nullptr && scene.critters().kindOf(id) == CombatantKind::Golem) {
                costumes.insert(costume);
            }
        }
        return costumes.size();
    };
    const usize critters = scene.critters().count();
    CHECK(fixture->say("spawn golem") == "Spawned a golem");
    CHECK(golemCostumes() == 1);
    CHECK(fixture->say("spawn general") == "Spawned a general");
    CHECK(fixture->say("spawn gargoyle lion") == "Spawned a gargoyle");
    CHECK(fixture->say("spawn critter golem B1") == "Spawned a golem");
    CHECK(golemCostumes() == 2);
    CHECK(scene.critters().count() == critters + 4);
    const std::vector<ConsoleAction> great(Critters::kMost, ConsoleAction{0, "spawn golem"});
    const auto full = fixture->sharedStep(great);
    REQUIRE(full.consoleReplies.size() == great.size());
    CHECK(full.consoleReplies.back().text == "No room or artwork for golem");
    reopen();
    const usize generators = scene.generators().count();
    CHECK(fixture->say("spawn generator rat 2") == "Stood a tier 2 RAT generator");
    CHECK(scene.generators().count() == generators + 1);
    CHECK(fixture->say("spawn generator special") ==
          "A mixed brood needs a Temple (E) or Underworld (F) map.");
    const usize before = roster();
    CHECK(fixture->say("spawn generator special E1") == "Stood a tier 1 SPECIAL generator");
    CHECK(scene.generators().count() == generators + 2);
    CHECK(scene.generators().kindOf(static_cast<s32>(scene.generators().count()) - 1) ==
          Generators::kTempleBrood);
    CHECK(roster() > before);
    CHECK(fixture->say("spawn generator zz") ==
          "No enemy kind named ZZ for a generator; list enemies names them");
    reopen();
    const std::string item = fixture->world.placedItems().item(0).name;
    const std::string object = fixture->world.layout().objects().front().name;
    CHECK(item == "GAPPLE");
    CHECK(object == "G2POLYSURF#000");
    const usize placed = fixture->world.placedItems().size();
    CHECK(fixture->say("spawn item " + item) == "Dropped GAPPLE");
    CHECK(fixture->world.placedItems().size() == placed + 1);
    CHECK(fixture->say("spawn item " + item + " G1") ==
          "Pickups come from the current level; omit the map.");
    CHECK(fixture->say("spawn item NOPE") == "No pickup named NOPE");
    CHECK(fixture->say("spawn " + item) == "Dropped GAPPLE");
    CHECK(fixture->world.placedItems().size() == placed + 2);
    CHECK(fixture->say("spawn " + object) == "Stood G2POLYSURF#000 of G2");
    CHECK(scene.spawnedObjects().count() == 1);
    CHECK(fixture->say("spawn object " + object) == "Stood G2POLYSURF#000 of G2");
    CHECK(scene.spawnedObjects().count() == 2);
    CHECK(fixture->say("spawn object NOPE") == "No object named NOPE in G2");
    CHECK(fixture->say("spawn NOPE") == "No object named NOPE in G2");
    CHECK(fixture->say("spawn object NOPE G1") == "No object named NOPE in G1");
    CHECK(fixture->say("spawn " + item + " G1") == "No object named GAPPLE in G1");
    CHECK(scene.spawnedObjects().count() == 2);
    WorldLayout fieldsLayout;
    REQUIRE(fieldsLayout.load(fixture->root / g1->directory));
    const std::string borrowed = fieldsLayout.objects().front().name;
    CHECK(fixture->say("spawn object " + borrowed + " G1") == "Stood " + borrowed + " of G1");
    CHECK(scene.spawnedObjects().count() == 3);
    reopen();

    fixture.reset();
    auto tower = std::make_unique<Fixture>("L1");
    CHECK(tower->say("suicide") == "Nobody falls in the tower.");
    CHECK_FALSE(tower->scene.roster().fallen(0));
    const PlayerActor* owner = tower->scene.actor(1);
    REQUIRE(owner != nullptr);
    const Vec3 at = owner->position();
    const f32 yaw = owner->yaw();
    const PlayerActor* first = tower->scene.actor(0);
    REQUIRE(first != nullptr);
    REQUIRE(first->position() != at);
    const auto reopened = tower->sayStep("unlock_tower", 1);
    CHECK(reopened.consoleReplies.front().text == "The tower stands open to the party.");
    CHECK(reopened.outcome == PlayOutcome::Travel);
    CHECK(tower->scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{LevelRef::tower(), at, yaw});
    CHECK(tower->scene.destination() == LevelRef::tower());
    CHECK_FALSE(tower->scene.secretTravel());
    CHECK(tower->save(0).progress().relics.runeCount() == Relics::kRuneCount);
}

TEST_CASE("every shared verb answers offline in offline play's words", "[native-console][assets]") {
    test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2");
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    fixture->emptyHands();
    PlayScene::LocalSnapshot opened;
    REQUIRE(scene.saveLocal(opened));
    const auto reopen = [&] { REQUIRE(scene.restoreLocal(opened)); };

    CHECK(fixture->offlineSay("god") == "God mode on");
    CHECK(scene.cheats(0).god);
    CHECK_FALSE(scene.cheats(1).god);
    CHECK(fixture->offlineSay("god x") == "This command toggles without arguments.");
    CHECK(scene.cheats(0).god);
    CHECK(fixture->offlineSay("god") == "God mode off");
    CHECK_FALSE(scene.cheats(0).god);
    CHECK(fixture->offlineSay("notarget", 1) == "The enemies no longer see you");
    CHECK(scene.cheats(1).noTarget);
    CHECK_FALSE(scene.cheats(0).noTarget);
    CHECK(fixture->offlineSay("notarget x", 1) == "This command toggles without arguments.");
    CHECK(fixture->offlineSay("notarget", 1) == "The enemies see you again");
    CHECK_FALSE(scene.cheats(1).noTarget);
    CHECK(fixture->offlineSay("noclip", 1) ==
          "Noclip on: the movement keys or left stick fly you as the camera looks, Q and E or the "
          "right stick up and down, Shift slows");
    CHECK(scene.cheats(1).noclip);
    CHECK(fixture->offlineSay("noclip x", 1) == "This command toggles without arguments.");
    CHECK(fixture->offlineSay("noclip", 1) == "Noclip off");
    CHECK_FALSE(scene.cheats(1).noclip);

    const s32 gold = fixture->save(0).gold;
    CHECK(fixture->offlineSay("get gold 37") == "Got 37 gold");
    CHECK(fixture->save(0).gold == gold + 37);
    CHECK(fixture->offlineSay("get exp 10") == "10 experience: level 1");
    CHECK(fixture->offlineSay("get level 5") == "Level 5");
    CHECK(fixture->save(0).experience() == levelExperience(5));
    CHECK(fixture->offlineSay("get keys 2") == "Got 2 keys");
    CHECK(fixture->offlineSay("get potion 2 acid") == "Got 0 potions");
    CHECK(fixture->offlineSay("get potions 2") == "Got 0 potions");
    CHECK(fixture->save(0).progress().inventory.potions.size() == 4);
    CHECK(fixture->offlineSay("get supershot 3") == "Got supershot, 3 charges");
    CHECK(fixture->offlineSay("get levitate 30") == "Got levitate for 30 seconds");
    CHECK(fixture->offlineSay("get health 50") == "Health is full already");
    CHECK(fixture->offlineSay("get") == kGetUsage);
    CHECK(fixture->offlineSay("get banana") == "No item named banana; list items names them");
    CHECK(fixture->offlineSay("get exp 0") == "get exp <points>: how much to add");
    reopen();

    fixture->edit(1, [](auto& value) { value.gold = 0; });
    fixture->edit(1, [](auto& value) { value.progress().lifetime.goldFound = 0; });
    CHECK(fixture->offlineSay(std::format("get gold {}", kLargestGrant), 1) == kOverGrant);
    CHECK(fixture->save(1).gold == 0);
    CHECK(fixture->save(1).progress().lifetime.goldFound == 0);
    CHECK(fixture->offlineSay(std::format("get exp {}", kOverCap), 1) == kOverGrant);
    CHECK(fixture->offlineSay("get levitate nan", 1) == kOverGrant);
    fixture->edit(0, [](auto& value) { value.progress().experience = kNearlyFull; });
    CHECK(fixture->offlineSay("get exp 1000000") ==
          "That experience grant would exceed the character's counter.");
    CHECK(fixture->save(0).experience() == kNearlyFull);
    reopen();

    CHECK(fixture->offlineSay("goto 1 2 3") == "Moved to 1.0 2.0 3.0");
    CHECK(scene.actor(0)->position().x == Catch::Approx(1.0f));
    CHECK(scene.actor(0)->position().z == Catch::Approx(3.0f));
    CHECK(scene.actor(1)->position().x == Catch::Approx(1.0f + PlayScene::kSpawnSpacing));
    CHECK(fixture->offlineSay("goto Z9") == "No map named Z9; list maps names them");
    CHECK_FALSE(scene.consoleTravelRequest());
    const auto g1 = fixture->catalog.byName("G1");
    const auto s1 = fixture->catalog.byName("S1");
    REQUIRE(g1);
    REQUIRE(s1);
    struct Travel {
        std::string_view line;
        std::string_view reply;
        PlayScene::ConsoleTravelRequest request;
        bool secret = false;
    };
    for (const Travel& travel : std::to_array<Travel>(
             {{"goto G1", "Going to G1 (Fields)", {*g1, std::nullopt, std::nullopt}},
              {"goto g1 4 5 6", "Going to G1 (Fields)", {*g1, Vec3{4, 5, 6}, std::nullopt}},
              {"goto tower",
               "Going to L1 (Tower)",
               {LevelRef::tower(), std::nullopt, std::nullopt}},
              {"goto S1", "Going to S1 (Lab)", {*s1, std::nullopt, std::nullopt}, true}})) {
        CAPTURE(travel.line);
        const auto stepped = fixture->offlineSayStep(std::string(travel.line));
        CHECK(stepped.replies.front().text == travel.reply);
        CHECK(stepped.outcome == PlayOutcome::Travel);
        CHECK(scene.consoleTravelRequest() == travel.request);
        CHECK(scene.secretTravel() == travel.secret);
        reopen();
    }
    const Vec3 before = scene.actor(0)->position();
    CHECK(fixture->offlineSay("goto nan 0 0") == kOutOfRange);
    CHECK(fixture->offlineSay("goto 0 1e7 0") == kOutOfRange);
    CHECK(scene.actor(0)->position() == before);
    reopen();

    CHECK(fixture->offlineSay("suicide x") == "suicide takes no arguments.");
    CHECK_FALSE(scene.roster().fallen(0));
    CHECK(fixture->offlineSay("suicide") == "2 fallen");
    CHECK(scene.roster().fallen(0));
    CHECK(scene.roster().fallen(1));
    CHECK(fixture->offlineSay("suicide") == "Nobody was standing.");
    CHECK(fixture->offlineSay("goto 1 2 3") == "Nobody is standing to move.");
    reopen();

    CHECK(fixture->offlineSay("unlock_tower x") == "unlock_tower takes no arguments.");
    CHECK(fixture->save(0).progress().relics.runeCount() == 0);
    const auto unlocked = fixture->offlineSayStep("unlock_tower");
    CHECK(unlocked.replies.front().text == "The tower stands open to 2 characters.");
    CHECK(unlocked.outcome == PlayOutcome::Running);
    CHECK_FALSE(scene.consoleTravelRequest());
    for (s32 seat = 0; seat < kSeats; ++seat) {
        CHECK(fixture->save(seat).progress().relics.runeCount() == Relics::kRuneCount);
    }
    reopen();
    leave(*fixture, 1);
    CHECK(fixture->offlineSay("unlock_tower") == "The tower stands open to 1 character.");
    CHECK(fixture->save(0).progress().relics.runeCount() == Relics::kRuneCount);
    CHECK(fixture->save(1).progress().relics.runeCount() == 0);
    reopen();

    for (s32 seat = 0; seat < kSeats; ++seat) {
        leave(*fixture, seat);
    }
    const auto nobody = fixture->offlineSayStep("unlock_tower");
    CHECK(nobody.replies.front().text == "Nobody is in to open it for.");
    CHECK(nobody.outcome == PlayOutcome::Running);
    CHECK_FALSE(scene.consoleTravelRequest());
    for (s32 seat = 0; seat < kSeats; ++seat) {
        CHECK(fixture->save(seat).progress().relics.runeCount() == 0);
    }
    reopen();

    CHECK(fixture->offlineSay("spawn") == kSpawnUsage);
    CHECK(fixture->offlineSay("spawn grunt 1 ZZ9") == kSpawnUsage);
    CHECK(fixture->offlineSay("spawn gru 1 ZZ9") == "No map named ZZ9; list maps names them");
    CHECK(fixture->offlineSay("spawn gru 4") == "A tier is 1 to 3");
    CHECK(fixture->offlineSay("spawn gru 1 21") == "A count is 1 to 20");
    CHECK(fixture->offlineSay("spawn enemy zz") ==
          "No enemy kind named ZZ; list enemies names them");
    const auto roster = [&scene] {
        const LevelInfo* now = scene.opponents().levelNow();
        REQUIRE(now != nullptr);
        return now->enemies.size();
    };
    const usize enemies = scene.enemies().count();
    const usize own = roster();
    CHECK(fixture->offlineSay("spawn gru 2 3") == "Spawned 3 GRU at tier 2");
    CHECK(scene.enemies().count() == enemies + 3);
    CHECK(roster() == own);
    CHECK(fixture->offlineSay("spawn enemy gru 2 2 G1") == "Spawned 2 GRU at tier 2");
    CHECK(scene.enemies().count() == enemies + 5);
    const std::vector<ConsoleAction> swarm(5, ConsoleAction{0, "spawn gru 1 20"});
    const auto crowded = fixture->offlineStep(swarm);
    REQUIRE(crowded.replies.size() == swarm.size());
    CHECK(crowded.replies.back().text == "No room for GRU here, or its kind is missing");
    CHECK(scene.enemies().count() == static_cast<usize>(scene.enemies().most()));

    const usize crowdedRoster = roster();
    CHECK(fixture->offlineSay("spawn gru 1 1 E1") ==
          "No room for GRU here, or its kind is missing");
    CHECK(roster() == crowdedRoster);
    reopen();
    const usize openedRoster = roster();
    CHECK(fixture->offlineSay("spawn gru 1 1 E1") == "Spawned 1 GRU at tier 1");
    CHECK(roster() > openedRoster);
    reopen();
    const usize critters = scene.critters().count();
    CHECK(fixture->offlineSay("spawn golem") == "Spawned a golem");
    CHECK(fixture->offlineSay("spawn general") == "Spawned a general");
    CHECK(fixture->offlineSay("spawn gargoyle lion") == "Spawned a GAR_LION");
    CHECK(fixture->offlineSay("spawn critter golem B1") == "Spawned a golem");
    CHECK(scene.critters().count() == critters + 4);
    CHECK(fixture->offlineSay("spawn critter dragon") ==
          "A critter is a golem, a general or a gargoyle");
    const std::vector<ConsoleAction> great(Critters::kMost, ConsoleAction{0, "spawn golem"});
    const auto full = fixture->offlineStep(great);
    REQUIRE(full.replies.size() == great.size());
    CHECK(full.replies.back().text == "No room for a golem here, or its kind is missing");
    reopen();
    const usize generators = scene.generators().count();
    CHECK(fixture->offlineSay("spawn generator rat 2") == "Stood a tier 2 RAT generator");
    CHECK(scene.generators().count() == generators + 1);
    CHECK(fixture->offlineSay("spawn generator special") ==
          "A mixed brood is the temple's (E) or the underworld's (F); name a map of either");
    const usize broodRoster = roster();
    CHECK(fixture->offlineSay("spawn generator special E1") == "Stood a tier 1 SPECIAL generator");
    CHECK(scene.generators().count() == generators + 2);
    CHECK(scene.generators().kindOf(static_cast<s32>(scene.generators().count()) - 1) ==
          Generators::kTempleBrood);
    CHECK(roster() > broodRoster);
    CHECK(fixture->offlineSay("spawn generator zz") ==
          "No enemy kind named ZZ for a generator; list enemies names them");
    reopen();
    const std::string item = fixture->world.placedItems().item(0).name;
    const std::string object = fixture->world.layout().objects().front().name;
    const usize placed = fixture->world.placedItems().size();
    CHECK(fixture->offlineSay("spawn item " + item) == "Dropped GAPPLE");
    CHECK(fixture->world.placedItems().size() == placed + 1);
    CHECK(fixture->offlineSay("spawn item " + item + " G1") ==
          "Pickups come from the level in play alone; name one without a map");
    CHECK(fixture->offlineSay("spawn item NOPE") ==
          "No pickup record named NOPE here; list items names them");
    CHECK(fixture->offlineSay("spawn " + item) == "Dropped GAPPLE");
    CHECK(fixture->world.placedItems().size() == placed + 2);
    CHECK(fixture->offlineSay("spawn " + object) == "Stood G2POLYSURF#000 of G2");
    CHECK(fixture->offlineSay("spawn object " + object) == "Stood G2POLYSURF#000 of G2");
    CHECK(scene.spawnedObjects().count() == 2);
    CHECK(fixture->offlineSay("spawn object NOPE") ==
          "Nothing named NOPE in G2; list objects G2 names what there is");
    CHECK(fixture->offlineSay("spawn NOPE") ==
          "Nothing named NOPE here; list items, objects, enemies or critters name what there is");
    CHECK(fixture->offlineSay("spawn object NOPE G1") ==
          "Nothing named NOPE in G1; list objects G1 names what there is");
    CHECK(fixture->offlineSay("spawn " + item + " G1") ==
          "Nothing named GAPPLE in G1; list objects G1 names what there is");
    WorldLayout fieldsLayout;
    REQUIRE(fieldsLayout.load(fixture->root / g1->directory));
    const std::string borrowed = fieldsLayout.objects().front().name;
    CHECK(fixture->offlineSay("spawn object " + borrowed + " G1") == "Stood G1POLYSET#0 of G1");
    CHECK(scene.spawnedObjects().count() == 3);

    fixture.reset();
    auto tower = std::make_unique<Fixture>("L1");
    CHECK(tower->offlineSay("suicide") == "Nobody falls in the tower.");
    CHECK_FALSE(tower->scene.roster().fallen(0));
    const PlayerActor* asker = tower->scene.actor(1);
    REQUIRE(asker != nullptr);
    const Vec3 at = asker->position();
    const f32 yaw = asker->yaw();
    REQUIRE(tower->scene.actor(0)->position() != at);
    const auto reopened = tower->offlineSayStep("unlock_tower", 1);
    CHECK(reopened.replies.front().text == "The tower stands open to 2 characters.");
    CHECK(reopened.outcome == PlayOutcome::Travel);
    CHECK(tower->scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{LevelRef::tower(), at, yaw});
    CHECK_FALSE(tower->scene.secretTravel());
    CHECK(tower->save(0).progress().relics.runeCount() == Relics::kRuneCount);
}
