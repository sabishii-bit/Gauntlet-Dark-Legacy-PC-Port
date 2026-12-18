#include <functional>
#include <memory>

#include "engine/assets/WorldLayout.h"
#include "engine/math/Math.h"
#include "engine/math/PortableMath.h"

#include "PlaySceneConsoleFixture.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/console/NoclipMotion.h"
#include "game/critters/Critters.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/ExitPortals.h"
#include "game/level/SpawnedObjects.h"
#include "game/players/ItemPickup.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/InputCommand.h"
#include "game/scenes/ConsoleStage.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"

TEST_CASE("an offline step chooses offline play's reply where the shared game words its own",
          "[native-console][assets]") {
    test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2");
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    PlayScene::LocalSnapshot opened;
    REQUIRE(scene.saveLocal(opened));
    const std::string item = fixture->world.placedItems().item(0).name;
    const auto on = [](ConsoleCheats cheats) {
        return [cheats](Fixture& stage) { stage.scene.setCheats(0, cheats); };
    };
    const auto everyoneFallen = [](Fixture& stage) {
        for (s32 seat = 0; seat < kSeats; ++seat) {
            REQUIRE(stage.scene.kill(seat));
        }
    };
    const auto everyoneLeft = [](Fixture& stage) {
        for (s32 seat = 0; seat < kSeats; ++seat) {
            leave(stage, seat);
        }
    };
    const auto swarmFull = [](Fixture& stage) {
        const std::vector<ConsoleAction> swarm(5, ConsoleAction{0, "spawn gru 1 20"});
        stage.sharedStep(swarm);
        REQUIRE(stage.scene.enemies().count() == static_cast<usize>(stage.scene.enemies().most()));
    };
    const auto crittersFull = [](Fixture& stage) {
        const std::vector<ConsoleAction> great(Critters::kMost, ConsoleAction{0, "spawn golem"});
        stage.sharedStep(great);
    };
    struct Pair {
        std::string line;
        std::string_view offline;
        std::string_view shared;
        std::function<void(Fixture&)> setup;
    };
    const std::vector<Pair> pairs{
        {"god", "God mode on", "god on", {}},
        {"god", "God mode off", "god off", on({.god = true})},
        {"notarget", "The enemies no longer see you", "notarget on", {}},
        {"notarget", "The enemies see you again", "notarget off", on({.noTarget = true})},
        {"noclip",
         "Noclip on: the movement keys or left stick fly you as the camera looks, Q and E or the "
         "right stick up and down, Shift slows",
         "noclip on",
         {}},
        {"noclip", "Noclip off", "noclip off", on({.noclip = true})},
        {"god x",
         "This command toggles without arguments.",
         "This command toggles without arguments.",
         {}},
        {"suicide", "2 fallen", "2 fallen", {}},
        {"suicide", "Nobody was standing.", "0 fallen", everyoneFallen},
        {"suicide x", "suicide takes no arguments.", "suicide takes no arguments.", {}},
        {"unlock_tower",
         "The tower stands open to 2 characters.",
         "The tower stands open to the party.",
         {}},
        {"unlock_tower", "Nobody is in to open it for.", "The tower stands open to the party.",
         everyoneLeft},
        {"unlock_tower x",
         "unlock_tower takes no arguments.",
         "unlock_tower takes no arguments.",
         {}},
        {"goto 1 2 3", "Moved to 1.0 2.0 3.0", "Moved the party.", {}},
        {"goto 1 2 3", "Nobody is standing to move.", "Nobody is standing.", everyoneFallen},
        {"goto nan 0 0", kOutOfRange, kOutOfRange, {}},
        {"goto Z9", "No map named Z9; list maps names them", "No map named Z9", {}},
        {"goto G1", "Going to G1 (Fields)", "Going to G1 (Fields)", {}},
        {"get gold 2147483647", kOverGrant, kOverGrant, {}},
        {"spawn gru 1 ZZ9", "No map named ZZ9; list maps names them", "No map named ZZ9", {}},
        {"spawn gru 2 3", "Spawned 3 GRU at tier 2", "Spawned 3 GRU at tier 2", {}},
        {"spawn gru 1 1", "No room for GRU here, or its kind is missing", "Spawned 0 GRU at tier 1",
         swarmFull},
        {"spawn gargoyle lion", "Spawned a GAR_LION", "Spawned a gargoyle", {}},
        {"spawn golem", "No room for a golem here, or its kind is missing",
         "No room or artwork for golem", crittersFull},
        {"spawn generator special",
         "A mixed brood is the temple's (E) or the underworld's (F); name a map of either",
         "A mixed brood needs a Temple (E) or Underworld (F) map.",
         {}},
        {"spawn item " + item + " G1",
         "Pickups come from the level in play alone; name one without a map",
         "Pickups come from the current level; omit the map.",
         {}},
        {"spawn item NOPE",
         "No pickup record named NOPE here; list items names them",
         "No pickup named NOPE",
         {}},
        {"spawn object NOPE",
         "Nothing named NOPE in G2; list objects G2 names what there is",
         "No object named NOPE in G2",
         {}},
        {"spawn NOPE",
         "Nothing named NOPE here; list items, objects, enemies or critters name what there is",
         "No object named NOPE in G2",
         {}},
        {"spawn " + item + " G1",
         "Nothing named GAPPLE in G1; list objects G1 names what there is",
         "No object named GAPPLE in G1",
         {}},
    };
    for (const Pair& pair : pairs) {
        CAPTURE(pair.line);
        REQUIRE(scene.restoreLocal(opened));
        if (pair.setup) {
            pair.setup(*fixture);
        }
        CHECK(fixture->offlineSay(pair.line) == pair.offline);
        REQUIRE(scene.restoreLocal(opened));
        if (pair.setup) {
            pair.setup(*fixture);
        }
        CHECK(fixture->say(pair.line) == pair.shared);
    }
}

TEST_CASE("while the party is on its way every verb is refused", "[native-console][assets]") {
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    const s32 gold = fixture->save(0).gold;
    const std::array leaving{ConsoleAction{0, "goto G1"}, ConsoleAction{1, "god"},
                             ConsoleAction{0, "get gold 1"}};
    const auto first = fixture->sharedStep(leaving);
    CHECK(first.outcome == PlayOutcome::Travel);
    REQUIRE(first.consoleReplies.size() == leaving.size());
    CHECK(first.consoleReplies[0].text == "Going to G1 (Fields)");
    CHECK(first.consoleReplies[1].text == kOnItsWay);
    CHECK(first.consoleReplies[2].text == kOnItsWay);
    CHECK(first.consoleReplies[1].seat == 1);
    CHECK_FALSE(scene.cheats(1).god);
    CHECK(fixture->save(0).gold == gold);
    const auto bound = scene.nativeAgreementDigest();
    REQUIRE(bound);
    const auto every = awayLines();
    const auto later = fixture->sharedStep(every);
    CHECK(later.outcome == PlayOutcome::Travel);
    checkRefusedAway(every, later.consoleReplies);
    CHECK(scene.consoleTravelRequest()->destination.name == "G1");
    CHECK(scene.nativeAgreementDigest() == bound);
}

TEST_CASE("while the party goes through an exit every verb is refused",
          "[native-console][assets]") {
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    const ExitPortals& portals = scene.portals();
    std::optional<Vec3> exit;
    for (usize i = 0; i < portals.size() && !exit; ++i) {
        if (!portals.portal(i).secret) {
            exit = portals.portal(i).position;
        }
    }
    REQUIRE(exit);
    REQUIRE(scene.relocate(*exit));
    for (s32 i = 0; i < kExitTicks && !scene.leaving(); ++i) {
        REQUIRE(fixture->sharedStep().outcome == PlayOutcome::Running);
    }
    REQUIRE(scene.leaving());
    REQUIRE_FALSE(scene.consoleTravelRequest());

    PlayScene::LocalSnapshot going;
    REQUIRE(scene.saveLocal(going));
    const u64 tick = fixture->tick;
    const auto every = awayLines();
    const auto asked = fixture->sharedStep(every);
    checkRefusedAway(every, asked.consoleReplies);
    CHECK_FALSE(scene.consoleTravelRequest());
    const auto refused = scene.nativeAgreementDigest();
    REQUIRE(refused);
    REQUIRE(scene.restoreLocal(going));
    fixture->tick = tick;
    const auto plain = fixture->sharedStep();
    CHECK(asked.outcome == plain.outcome);
    CHECK(scene.nativeAgreementDigest() == refused);

    REQUIRE(scene.restoreLocal(going));
    std::vector<ConsoleAction> offline = every;
    offline.push_back({0, "spawn grunt"});
    offline.push_back({0, "goto G1"});
    const auto local = fixture->offlineStep(offline);
    checkRefusedAway(offline, local.replies);
    CHECK_FALSE(scene.consoleTravelRequest());
    CHECK_FALSE(scene.cheats(0).god);
}

TEST_CASE("every verb the wire admits reaches its branch", "[native-console][assets]") {
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    PlayScene::LocalSnapshot opened;
    REQUIRE(scene.saveLocal(opened));
    struct Line {
        std::string_view line;
        std::string_view reply;
    };
    constexpr std::array<Line, 8> kLines{{{"GOD", "god on"},
                                          {"NoTarget", "notarget on"},
                                          {"noclip", "noclip on"},
                                          {"Get gold 1", "Got 1 gold"},
                                          {"spawn gru", "Spawned 1 GRU at tier 1"},
                                          {"Suicide", "2 fallen"},
                                          {"goto 1 2 3", "Moved the party."},
                                          {"UNLOCK_TOWER", "The tower stands open to the party."}}};
    for (const Line& line : kLines) {
        CAPTURE(line.line);
        REQUIRE(scene.restoreLocal(opened));
        REQUIRE(ConsoleAction{0, std::string{line.line}}.valid());
        const std::string reply = fixture->say(std::string{line.line});
        CHECK(reply != "Unknown shared console command.");
        CHECK(reply == line.reply);
    }
}

TEST_CASE("shared noclip flies at full speed from the first tick", "[native-console][assets]") {
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    const Vec3 start = scene.actor(1)->position();
    const Vec3 still = scene.actor(0)->position();
    const Vec3 wish{0.5f, 0.0f, -0.5f};
    PlayScene::Inputs inputs;
    inputs[1].consoleFlight = wish;
    const std::array actions{ConsoleAction{1, "noclip"}};
    REQUIRE(fixture->sharedStep(actions, inputs).outcome == PlayOutcome::Running);
    const Vec3 offset = wish * NoclipMotion::kSpeed * static_cast<f32>(kStep);
    CHECK(scene.actor(1)->position() == start + offset);
    CHECK(scene.actor(1)->yaw() == Catch::Approx(portable::atan2(wish.x, wish.z)));
    CHECK(scene.actor(0)->position() == still);
    REQUIRE(fixture->sharedStep({}, inputs).outcome == PlayOutcome::Running);
    CHECK(scene.actor(1)->position() == start + offset + offset);
}

TEST_CASE("noclip flown through the scene moves by the eased velocity",
          "[native-console][assets]") {
    constexpr s32 kFlightTicks = 10;
    constexpr f32 kPlaceMargin = 1.0e-3f;
    constexpr f32 kWireStep = 1.0f / 127.0f;
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    REQUIRE(fixture->say("noclip", 1) == "noclip on");
    const auto seconds = static_cast<f32>(kStep);
    const NoclipMotion::Wish ahead{.direction = glm::normalize(Vec3{1.0f, 0.5f, -1.0f})};
    const NoclipMotion::Wish aside{.direction = Vec3{-1.0f, 0.0f, 0.0f}};
    NoclipMotion flight;

    const auto flies = [&](const Vec3& start, const Vec3& wish) {
        CHECK(scene.actor(1)->position() == start + wish * NoclipMotion::kSpeed * seconds);
        CHECK(scene.actor(1)->yaw() == Catch::Approx(portable::atan2(wish.x, wish.z)));
    };

    for (s32 tick = 0; tick < kFlightTicks; ++tick) {
        const bool turned = tick >= kFlightTicks / 2;
        const NoclipMotion::Wish& wish = turned ? aside : ahead;
        const Vec3 start = scene.actor(1)->position();
        PlayScene::Inputs inputs;
        inputs[1].consoleFlight = flight.fly(wish, seconds);
        REQUIRE(fixture->offlineStep({}, inputs).outcome == PlayOutcome::Running);
        flies(start, inputs[1].consoleFlight);
        const Vec3 moved = scene.actor(1)->position() - start;
        const Vec3 eased = flight.velocity() * seconds;
        CHECK(moved.x == Catch::Approx(eased.x).margin(kPlaceMargin));
        CHECK(moved.y == Catch::Approx(eased.y).margin(kPlaceMargin));
        CHECK(moved.z == Catch::Approx(eased.z).margin(kPlaceMargin));
        CHECK(glm::length(moved) < NoclipMotion::kSpeed * seconds);
        if (turned) {
            CHECK(scene.actor(1)->yaw() !=
                  Catch::Approx(portable::atan2(aside.direction.x, aside.direction.z)));
        }
    }

    for (s32 tick = 0; tick < kFlightTicks; ++tick) {
        const Vec3 start = scene.actor(1)->position();
        PlayScene::Inputs inputs;
        inputs[1].consoleFlight = InputCommand{.aimDirection = std::nullopt,
                                               .console = std::nullopt,
                                               .consoleFlight = flight.fly(aside, seconds)}
                                      .steadied()
                                      .consoleFlight;
        REQUIRE(fixture->sharedStep({}, inputs).outcome == PlayOutcome::Running);
        flies(start, inputs[1].consoleFlight);
        CHECK(glm::all(glm::lessThanEqual(
            glm::abs(inputs[1].consoleFlight - flight.velocity() / NoclipMotion::kSpeed),
            Vec3{kWireStep})));
    }

    flight.reset();
    const Vec3 start = scene.actor(1)->position();
    const f32 facing = scene.actor(1)->yaw();
    PlayScene::Inputs inputs;
    inputs[1].consoleFlight =
        flight.fly(NoclipMotion::Wish{.direction = Vec3{0.0f, 1.0f, 0.0f}}, seconds);
    REQUIRE(fixture->offlineStep({}, inputs).outcome == PlayOutcome::Running);
    CHECK(scene.actor(1)->position() ==
          start + inputs[1].consoleFlight * NoclipMotion::kSpeed * seconds);
    CHECK(scene.actor(1)->position().y > start.y);
    CHECK(scene.actor(1)->yaw() == facing);
}

TEST_CASE("the console's effects equal the same effects applied directly",
          "[native-console][assets]") {
    auto console = std::make_unique<Fixture>("G2");
    auto direct = std::make_unique<Fixture>("G2");
    REQUIRE(console->scene.nativeAgreementDigest() == direct->scene.nativeAgreementDigest());
    const Vec3 spot = console->scene.actor(0)->position() + Vec3{2.0f, 0.0f, 0.0f};
    struct Effect {
        ConsoleAction action;
        std::function<void(PlayScene&)> apply;
    };
    const std::array<Effect, 6> script{{
        {{0, "god"},
         [](PlayScene& scene) {
             auto cheats = scene.cheats(0);
             cheats.god = true;
             scene.setCheats(0, cheats);
         }},
        {{1, "notarget"},
         [](PlayScene& scene) {
             auto cheats = scene.cheats(1);
             cheats.noTarget = true;
             scene.setCheats(1, cheats);
         }},
        {{1, "get gold 37"},
         [](PlayScene& scene) {
             auto updated = *scene.liveSave(1);
             takeItem(updated, ItemOffer{static_cast<s32>(ItemKind::Gold), 37}, 1.0f, true);
             REQUIRE(scene.replaceSave(1, updated));
         }},
        {{0, "get supershot 3"},
         [](PlayScene& scene) {
             auto updated = *scene.liveSave(0);
             takeItem(updated, ItemOffer{powerup::kWeapon, 3, damage::kSuperShot, kForGood}, 1.0f,
                      true);
             REQUIRE(scene.replaceSave(0, updated));
         }},
        {{0, std::format("goto {} {} {}", spot.x, spot.y, spot.z)},
         [spot](PlayScene& scene) { REQUIRE(scene.relocate(spot)); }},
        {{1, "suicide"},
         [](PlayScene& scene) {
             for (s32 seat = 0; seat < PlayScene::kPlayerCount; ++seat) {
                 scene.kill(seat);
             }
         }},
    }};

    for (const Effect& effect : script) {
        CAPTURE(effect.action.line);
        const std::array actions{effect.action};
        const auto stepped = console->sharedStep(actions);
        REQUIRE(stepped.consoleReplies.size() == 1);
        CAPTURE(stepped.consoleReplies.front().text);
        effect.apply(direct->scene);
        const auto applied = direct->sharedStep();
        CHECK(stepped.outcome == applied.outcome);
        const auto expected = direct->scene.nativeAgreementDigest();
        REQUIRE(expected);
        CHECK(console->scene.nativeAgreementDigest() == expected);
    }
    CHECK(console->scene.cheats(0).god);
    CHECK(console->scene.roster().fallen(1));
}

TEST_CASE("an offline step applies the effects the shared step applies",
          "[native-console][assets]") {
    auto offline = std::make_unique<Fixture>("G2");
    auto shared = std::make_unique<Fixture>("G2");
    REQUIRE(offline->scene.nativeAgreementDigest() == shared->scene.nativeAgreementDigest());
    const std::string item = offline->world.placedItems().item(0).name;
    const std::string object = offline->world.layout().objects().front().name;
    const Vec3 spot = offline->scene.actor(0)->position() + Vec3{2.0f, 0.0f, 0.0f};
    const std::vector<std::vector<ConsoleAction>> script{
        {{0, "god"}, {1, "notarget"}, {1, "noclip"}},
        {{1, "get gold 37"}, {0, "get exp 10"}, {0, "get supershot 3"}, {1, "unlock_tower"}},
        {{0, std::format("goto {} {} {}", spot.x, spot.y, spot.z)}},
        {{0, "spawn gru 2 3"},
         {1, "spawn item " + item},
         {0, "spawn object " + object},
         {0, "spawn golem"}},
        {{1, "suicide"}},
        {{0, "goto G1"}},
    };

    for (const std::vector<ConsoleAction>& actions : script) {
        CAPTURE(actions.front().line);
        const auto local = offline->offlineStep(actions);
        const auto recorded = shared->sharedStep(actions);
        CHECK(local.outcome == recorded.outcome);
        REQUIRE(local.replies.size() == actions.size());
        REQUIRE(recorded.consoleReplies.size() == actions.size());
        for (usize i = 0; i < actions.size(); ++i) {
            CHECK(local.replies[i].seat == actions[i].seat);
            CHECK(recorded.consoleReplies[i].seat == actions[i].seat);
        }
        CHECK(offline->scene.consoleTravelRequest() == shared->scene.consoleTravelRequest());
        const auto expected = shared->scene.nativeAgreementDigest();
        REQUIRE(expected);
        CHECK(offline->scene.nativeAgreementDigest() == expected);
    }
    CHECK(offline->scene.consoleTravelRequest());
}

TEST_CASE("an offline step has no console spawn budget",
          "[native-console][native-console-spawn-limit][assets]") {
    auto offline = std::make_unique<Fixture>("G2");
    auto shared = std::make_unique<Fixture>("G2");
    const std::string object = offline->world.layout().objects().front().name;
    const std::string item = offline->world.placedItems().item(0).name;
    std::vector<ConsoleAction> crowded(ConsoleStageFacade::kMaximumConsoleSpawns,
                                       ConsoleAction{0, "spawn object " + object});
    crowded.push_back({0, "spawn item " + item});

    const auto local = offline->offlineStep(crowded);
    REQUIRE(local.replies.size() == crowded.size());
    CHECK(offline->scene.console().objects().count() == SpawnedObjects::kMaxObjects);
    CHECK(local.replies.back().text.starts_with("Dropped "));

    const auto recorded = shared->sharedStep(crowded);
    REQUIRE(recorded.consoleReplies.size() == crowded.size());
    CHECK(shared->scene.console().objects().count() == SpawnedObjects::kMaxObjects);
    CHECK(recorded.consoleReplies.back().text == "The stage's console spawn limit is reached.");
}

TEST_CASE("an offline step takes a console line the wire would not carry",
          "[native-console][assets]") {
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    constexpr std::string_view kGod = "god";
    const std::array actions{
        ConsoleAction{0, std::string{kGod} + std::string(kLongLine - kGod.size(), ' ')}};
    REQUIRE(actions.front().admitted());
    REQUIRE_FALSE(actions.front().valid());
    PlayScene::LocalSnapshot opened;
    REQUIRE(scene.saveLocal(opened));
    const u64 tick = fixture->tick;

    const auto refused = fixture->sharedStep(actions);
    REQUIRE(refused.consoleReplies.size() == 1);
    CHECK(refused.consoleReplies.front().text == kNoScene);
    CHECK_FALSE(scene.cheats(0).god);
    const auto digest = scene.nativeAgreementDigest();
    REQUIRE(digest);
    REQUIRE(scene.restoreLocal(opened));
    fixture->tick = tick;
    REQUIRE(fixture->sharedStep().outcome == PlayOutcome::Running);
    CHECK(scene.nativeAgreementDigest() == digest);

    REQUIRE(scene.restoreLocal(opened));
    const auto taken = fixture->offlineStep(actions);
    REQUIRE(taken.replies.size() == 1);
    CHECK(taken.replies.front().seat == 0);
    CHECK(scene.cheats(0).god);
}

TEST_CASE("a scene opened with carried cheats holds them from its first tick",
          "[native-console][assets]") {
    const ConsoleCheats every{.god = true, .noTarget = true, .noclip = true};
    std::array<ConsoleCheats, PlayOptions::kSeats> carried{};
    carried[0] = every;
    auto fixture = std::make_unique<Fixture>("G2", carried);
    auto& scene = fixture->scene;

    const auto holds = [&scene, &every] {
        CHECK(scene.cheats(0) == every);
        CHECK(scene.runtime(0)->ghost);
        CHECK(scene.opponents().unseen(0));
        CHECK(scene.cheats(1) == ConsoleCheats{});
        CHECK_FALSE(scene.runtime(1)->ghost);
        CHECK_FALSE(scene.opponents().unseen(1));
    };
    holds();
    REQUIRE(fixture->offlineStep().outcome == PlayOutcome::Running);
    holds();
}

TEST_CASE("cheats set on a scene resumed from a challenge hold", "[native-console][assets]") {
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    CHECK(fixture->say("god") == "god on");
    REQUIRE(fixture->sayStep("goto S1", 1).outcome == PlayOutcome::Travel);
    REQUIRE(scene.secretTravel());
    scene.suspendForChallenge();
    scene.resumeFromChallenge(scene.party());
    CHECK_FALSE(scene.consoleTravelRequest());

    const ConsoleCheats every{.god = true, .noTarget = true, .noclip = true};
    scene.setCheats(1, every);
    const auto holds = [&scene, &every] {
        CHECK(scene.cheats(0) == ConsoleCheats{.god = true});
        CHECK_FALSE(scene.runtime(0)->ghost);
        CHECK(scene.cheats(1) == every);
        CHECK(scene.runtime(1)->ghost);
        CHECK(scene.opponents().unseen(1));
    };
    holds();
    REQUIRE(fixture->sharedStep().outcome == PlayOutcome::Running);
    holds();
}

TEST_CASE("a level the console grants adds its hundred to health, no further than 9999",
          "[native-console][health-limit][assets]") {

    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    for (s32 i = 0; i < 1200 && scene.spawning(); ++i) {
        scene.step(step, {}, {});
    }
    REQUIRE_FALSE(scene.spawning());
    fixture->edit(0, [](auto& value) { value.progress().experience = levelExperience(97); });
    fixture->edit(0, [](auto& value) { value.progress().health = kHealthLimit; });
    scene.step(step, {}, {});
    CHECK(fixture->save(0).health() == kHealthLimit);
    const std::array actions{ConsoleAction{0, "get level 98"}};
    const auto said = scene.step(step, {}, actions);
    REQUIRE(said.replies.size() == 1);
    CHECK(said.replies.front().text == "Level 98");
    CHECK(fixture->save(0).health() == kHealthLimit);
    scene.step(step, {}, {});
    CHECK(fixture->save(0).health() == kHealthLimit);
}
