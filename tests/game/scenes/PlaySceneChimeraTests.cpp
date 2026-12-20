#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>

#include "engine/assets/WorldData.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "PlaySceneFixture.h"
#include "game/app/Scenario.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/Generators.h"
#include "game/level/LevelTriggers.h"
#include "game/players/ComboMove.h"
#include "game/players/PlayerControls.h"
#include "game/players/TurboMeter.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

TEST_CASE("Chimera scenario walks up the stairs before lowering the occupied platform",
          "[game][screens][camera][chimera-approach][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-a5-chimera.json");
    REQUIRE_FALSE(scenario.tower.position.has_value());
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto arena = levels.byName(scenario.level);
    REQUIRE(arena.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *arena));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, scenario.partyMembers(), scenario.tower));
    const auto* start = world.startPoint(0);
    const auto* boss = world.layout().findLocator(LocatorKind::Boss);
    REQUIRE(start != nullptr);
    REQUIRE(boss != nullptr);
    REQUIRE(scene.actor(0) != nullptr);
    CHECK(scene.actor(0)->position().x == Approx(start->position.x));
    CHECK(scene.actor(0)->position().z == Approx(start->position.z));
    const auto entranceFloor = world.collision().floorAt(start->position, 4, 10);
    REQUIRE(entranceFloor.has_value());
    CHECK(scene.actor(0)->position().y == Approx(entranceFloor->y));
    REQUIRE(scene.bosses().position() != nullptr);
    const Vec3 initialBoss = *scene.bosses().position();
    CHECK(glm::distance(initialBoss, boss->position) < 1.01f);
    CHECK(scene.bosses().facing() == Approx(boss->rotation.y));
    REQUIRE(world.layout().objects()[kA5Elevator].name == "A5ELEVATOR");
    const f32 initialLift = world.scene().worldTransform(kA5Elevator)[3].y;
    REQUIRE(scene.startCamera().active());
    REQUIRE(world.entranceCamera().has_value());
    CHECK(scene.viewCamera().position == world.entranceCamera()->position);
    CHECK(scene.cameras().bossCamera().pitch() == Approx(0.645772f).margin(0.001f));
    CHECK(scene.cameras().bossCamera().distance() == Approx(30.0f));
    WorldCamera previous = scene.viewCamera();
    for (s32 frame = 0; frame < rate * 30 && awaitingEntrance(scene); ++frame) {
        previous = scene.viewCamera();
        scene.update(1.0 / rate, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    CHECK(glm::distance(previous.position, scene.viewCamera().position) < 0.5f);
    CHECK_FALSE(scene.bosses().view().awake);

    for (s32 frame = 0; frame < rate * 2; ++frame) {
        scene.update(1.0 / rate, {});
    }
    CHECK_FALSE(world.triggers().opened(kA5Elevator));
    CHECK(world.scene().worldTransform(kA5Elevator)[3].y == Approx(initialLift));
    CHECK(*scene.bosses().position() == initialBoss);
    PlayScene::Inputs walking{};
    walking[0].move = {{0, 1}, 1};
    bool halfway = false;
    bool reachedTop = false;
    bool lowering = false;
    for (s32 frame = 0; frame < rate * 25; ++frame) {
        if (scene.actor(0)->position().z <= 10) {
            walking[0].move = {};
        }
        scene.update(1.0 / rate, walking);
        reachedTop |= scene.actor(0)->position().y > -0.5f;
        const f32 descent = initialLift - world.scene().worldTransform(kA5Elevator)[3].y;

        if (!lowering) {
            CHECK_FALSE(scene.bosses().view().awake);
        }
        lowering = lowering || descent > 0;
        if (!halfway && descent > 10 && descent < 20) {
            halfway = true;
            CHECK(scene.bosses().position()->y == Approx(initialBoss.y - descent).margin(0.2f));
            CHECK(reachedTop);
        }
    }
    CAPTURE(scene.actor(0)->position().y, scene.actor(0)->position().z);
    CHECK(reachedTop);
    CHECK(halfway);
    CHECK(world.triggers().opened(kA5Elevator));
    CHECK(world.scene().worldTransform(kA5Elevator)[3].y ==
          Approx(initialLift - kA5ElevatorTravel));
    CHECK(scene.bosses().position()->y == Approx(initialBoss.y - kA5ElevatorTravel).margin(0.2f));
    CHECK(scene.bosses().position()->x == Approx(initialBoss.x));

    CHECK(std::abs(scene.bosses().position()->z - initialBoss.z) <= 12.01f);
    CHECK(scene.bosses().view().awake);
    CHECK(scene.viewCamera().position.z > scene.actor(0)->position().z);
}

TEST_CASE("the Chimera sleeps with the party in its range until the arena lift starts, then wakes "
          "two seconds after it arms, its camera and its powerup clock engaged from the arming",
          "[game][screens][camera][chimera-approach][boss-support][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-a5-chimera.json");
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto arena = levels.byName(scenario.level);
    REQUIRE(arena.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *arena));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    party[0].save.progress().inventory.addPowerup(powerup::kArmor, armor::kFireArmor, 0,
                                                  kTimedArmor);
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, scenario.tower));
    for (s32 frame = 0; frame < rate * 30 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / rate, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE(world.layout().objects()[kA5Elevator].name == "A5ELEVATOR");
    const f32 initialLift = world.scene().worldTransform(kA5Elevator)[3].y;
    REQUIRE(scene.bosses().position() != nullptr);
    const Vec3 initialBoss = *scene.bosses().position();
    const f32 range = scene.bosses().fighter().data()->wakeThreshold();
    REQUIRE(range == 75);

    const LevelTriggers& triggers = world.triggers();
    const auto arenaTrigger = [&triggers](const LevelTrigger& trigger) {
        return trigger.target == static_cast<s32>(kA5Elevator) ||
               (trigger.next >= 0 && triggers.trigger(static_cast<usize>(trigger.next)).target ==
                                         static_cast<s32>(kA5Elevator));
    };

    constexpr f32 kStairs = 18;
    PlayScene::Inputs walking{};
    walking[0].move = {{0, 1}, 1};
    for (s32 frame = 0; frame < rate * 20 && scene.actor(0)->position().z > kStairs; ++frame) {
        scene.update(1.0 / rate, walking);
    }
    REQUIRE(scene.actor(0)->position().z <= kStairs);
    for (s32 frame = 0; frame < rate * 3; ++frame) {
        scene.update(1.0 / rate, {});
        const Vec3 away = scene.actor(0)->position() - *scene.bosses().position();
        CAPTURE(frame, away.x, away.y, away.z);
        REQUIRE(glm::length(away) <= range);
        REQUIRE(glm::length(Vec2{away.x, away.z}) <= range);
        for (usize i = 0; i < triggers.size(); ++i) {
            if (arenaTrigger(triggers.trigger(i))) {
                CHECK_FALSE(triggers.trigger(i).fired);
            }
        }
        CHECK_FALSE(scene.bosses().view().engaged);
        CHECK_FALSE(scene.cameras().bossSubject().engaged);
    }
    CHECK_FALSE(scene.bosses().view().awake);
    CHECK(world.scene().worldTransform(kA5Elevator)[3].y == initialLift);
    CHECK(armorLeft(scene) == kTimedArmor);

    const f32 seconds = 1.0f / static_cast<f32>(rate);
    std::optional<s32> lowered;
    std::optional<s32> woke;
    f32 descentAtWake = 0;
    for (s32 update = 0; update < rate * 20 && !woke; ++update) {
        if (scene.actor(0)->position().z <= 10) {
            walking[0].move = {};
        }
        scene.update(1.0 / rate, walking);
        CAPTURE(update);
        const f32 descent = initialLift - world.scene().worldTransform(kA5Elevator)[3].y;
        if (!lowered && descent > 0) {
            lowered = update;
        }
        const bool armed = lowered && update > *lowered;
        CHECK(scene.bosses().view().engaged == armed);
        CHECK(scene.cameras().bossSubject().engaged == armed);

        if (!armed) {
            CHECK(armorLeft(scene) == kTimedArmor);
        } else if (update == *lowered + 1) {
            CHECK(armorLeft(scene) == Approx(kTimedArmor - (3 * seconds)));
        }
        if (scene.bosses().view().awake) {
            woke = update;
            descentAtWake = descent;
        }
    }
    REQUIRE(lowered.has_value());
    REQUIRE(woke.has_value());
    CHECK(*woke - *lowered == (rate == 30 ? 62 : 122));

    constexpr f32 kClearOfEnds = 5;
    CHECK_FALSE(world.triggers().settled(kA5Elevator));
    CHECK(descentAtWake > kClearOfEnds);
    CHECK(descentAtWake < kA5ElevatorTravel - kClearOfEnds);
    CHECK(scene.bosses().position()->y == Approx(initialBoss.y - descentAtWake).margin(0.2f));
    for (s32 frame = 0; frame < rate; ++frame) {
        scene.update(1.0 / rate, {});
        CHECK(scene.bosses().view().awake);
    }
}

TEST_CASE("bringing the scimitar to the Chimera holds every step to two a second along each "
          "axis from the lift's arming until its roar, and the party stands turned to it for "
          "the second after it rises",
          "[game][screens][chimera-approach][legend][rite-hold][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-a5-chimera.json");
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto arena = levels.byName(scenario.level);
    REQUIRE(arena.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *arena));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;

    std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    PartyMember companion = party[0];
    companion.player = 1;
    party[0].save.progress().relics.addLegend(1);
    party.push_back(companion);
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, scenario.tower));
    for (s32 frame = 0; frame < rate * 30 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / rate, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    const LegendRite& rite = scene.bosses().legend();
    REQUIRE(rite.stage() == LegendRite::Stage::Carried);
    REQUIRE(rite.player() == 0);
    const f32 crawl = 2.0f / static_cast<f32>(rate);
    constexpr f32 kEpsilon = 1.0e-4f;
    constexpr f32 kStairs = 18;

    PlayScene::Inputs input{};
    f32 freest = 0;
    for (s32 frame = 0; frame < rate * 20 && scene.actor(0)->position().z > kStairs; ++frame) {
        input[0].move = {{0, 1}, 1};
        input[1].move = {{0, 1}, 1};
        const Vec3 from = scene.actor(0)->position();
        scene.update(1.0 / rate, input);
        REQUIRE_FALSE(scene.bosses().view().engaged);
        freest = std::max(freest, std::abs(scene.actor(0)->position().z - from.z));
    }
    CHECK(freest > crawl + 1.0e-3f);

    bool crawled = false;
    bool released = false;
    s32 heldUpdates = 0;
    f32 fastestCrawl = 0;
    std::optional<f32> facingAtRelease;
    std::optional<f32> bossBearingAtRelease;
    bool wasHeld = false;
    for (s32 update = 0; update < rate * 40 && !released; ++update) {
        const bool engaged = scene.bosses().view().engaged;
        const bool restrained = engaged && rite.restrainsParty();
        const bool held = rite.holdsParty();
        CAPTURE(update, engaged, restrained, held);
        if (wasHeld && !held) {

            facingAtRelease = scene.actor(1)->yaw();
            const Vec3 away = *scene.bosses().position() - scene.actor(1)->position();
            bossBearingAtRelease = std::atan2(away.x, away.z);
        }
        wasHeld = held;

        input[0].move = {{0, 1}, 1};
        input[1].move = held ? MoveInput{{1, 0}, 1} : MoveInput{{0, 1}, 1};
        const std::array from{scene.actor(0)->position(), scene.actor(1)->position()};
        scene.update(1.0 / rate, input);
        for (s32 player = 0; player < 2; ++player) {
            CAPTURE(player);
            const Vec3 moved = scene.actor(player)->position() - from[static_cast<usize>(player)];
            if (held) {
                CHECK(std::abs(moved.x) <= kEpsilon);
                CHECK(std::abs(moved.z) <= kEpsilon);
            } else if (restrained) {
                CHECK(std::abs(moved.x) <= crawl + kEpsilon);
                CHECK(std::abs(moved.z) <= crawl + kEpsilon);
                if (player == 0) {
                    fastestCrawl = std::max({fastestCrawl, std::abs(moved.x), std::abs(moved.z)});
                }
            }
        }
        crawled = crawled || restrained;
        heldUpdates += held ? 1 : 0;
        released = crawled && !rite.restrainsParty();
    }
    REQUIRE(crawled);
    REQUIRE(released);
    CHECK(fastestCrawl > crawl * 0.75f);

    CHECK(heldUpdates == rate - 1);
    REQUIRE(facingAtRelease.has_value());
    CHECK(std::abs(std::remainder(*facingAtRelease - *bossBearingAtRelease, 2.0f * kScenePi)) <
          0.1f);

    f32 freed = 0;
    for (s32 frame = 0; frame < rate; ++frame) {
        input[0].move = {{0, -1}, 1};
        input[1].move = {};
        const Vec3 from = scene.actor(0)->position();
        scene.update(1.0 / rate, input);
        freed = std::max(freed, std::abs(scene.actor(0)->position().z - from.z));
    }
    CHECK(freed > crawl + 1.0e-3f);
}

TEST_CASE("the Chimera slain in its scimitar's rite keeps the party held, then crawling with its "
          "potions barred, through its death throes, and frees it once its death has played",
          "[game][screens][chimera-approach][legend][rite-hold][boss-death][potion][assets]") {

    const auto root =
        test::assetOrSkip("LEVELS/LEVELA5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-a5-chimera.json");
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto arena = levels.byName(scenario.level);
    REQUIRE(arena.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *arena));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;

    std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    PartyMember companion = party[0];
    companion.player = 1;
    companion.save.progress().inventory.addPotions(1, 3);
    party[0].save.progress().relics.addLegend(1);
    party.push_back(companion);
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, scenario.tower));
    for (s32 frame = 0; frame < rate * 30 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / rate, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    const LegendRite& rite = scene.bosses().legend();
    REQUIRE(rite.stage() == LegendRite::Stage::Carried);
    const auto potions = [&scene] {
        return scene.actor(1)->save().progress().inventory.potions.size();
    };
    const f32 crawl = 2.0f / static_cast<f32>(rate);
    constexpr f32 kEpsilon = 1.0e-4f;

    PlayScene::Inputs input{};
    input[0].move = {{0, 1}, 1};
    input[1].move = {{0, 1}, 1};
    for (s32 frame = 0; frame < rate * 60 && !rite.holdsParty(); ++frame) {
        scene.update(1.0 / rate, input);
    }
    REQUIRE(rite.holdsParty());
    EnemyHit slay;
    slay.damage = 100000.0f;
    slay.player = 0;
    test::OpponentsSeam(scene).hurtBoss(slay);
    REQUIRE(scene.bosses().fighter().dying());

    input[0].move = {{-1, 0}, 1};
    input[1].move = {{1, 0}, 1};
    s32 heldSteps = 0;
    s32 crawledSteps = 0;
    bool gestured = false;
    for (s32 update = 0; update < rate * 20 && !scene.bosses().fighter().deathPlayed(); ++update) {
        const bool held = rite.holdsParty();
        CAPTURE(update, held);
        REQUIRE(rite.restrainsParty());
        input[1].usePotion = !held && crawledSteps == 0;
        const std::array from{scene.actor(0)->position(), scene.actor(1)->position()};
        scene.update(1.0 / rate, input);
        for (s32 player = 0; player < 2; ++player) {
            CAPTURE(player);
            const Vec3 moved = scene.actor(player)->position() - from[static_cast<usize>(player)];
            const f32 most = (held ? 0.0f : crawl) + kEpsilon;
            CHECK(std::abs(moved.x) <= most);
            CHECK(std::abs(moved.z) <= most);
        }
        gestured = gestured || scene.animator(1)->conjuring();
        heldSteps += held ? 1 : 0;
        crawledSteps += held ? 0 : 1;
        REQUIRE(scene.bosses().present());
    }
    input[1].usePotion = false;
    REQUIRE(scene.bosses().fighter().deathPlayed());
    CHECK(heldSteps > 0);
    CHECK(crawledSteps > rate);
    CHECK(gestured);
    CHECK(potions() == 3);

    CHECK_FALSE(rite.restrainsParty());
    const std::array from{scene.actor(0)->position(), scene.actor(1)->position()};
    scene.update(1.0 / rate, input);
    for (s32 player = 0; player < 2; ++player) {
        CAPTURE(player);
        const Vec3 moved = scene.actor(player)->position() - from[static_cast<usize>(player)];
        CHECK(std::max(std::abs(moved.x), std::abs(moved.z)) > crawl + 1.0e-3f);
    }
    PlayScene::Inputs potion{};
    potion[1].usePotion = true;
    scene.update(1.0 / rate, potion);
    for (s32 i = 0; i < rate * 4 && potions() == 3; ++i) {
        scene.update(1.0 / rate, {});
    }
    CHECK(potions() == 2);
    scene.close();
}

TEST_CASE("a legend item's bearer takes hold of no partner while it carries the item, whatever "
          "its place in the party, and is taken by one",
          "[game][screens][chimera-approach][legend][combo][assets]") {

    const auto root =
        test::assetOrSkip("LEVELS/LEVELA5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-a5-chimera.json");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto arena = levels.byName(scenario.level);
    REQUIRE(arena.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *arena));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;

    std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    PartyMember companion = party[0];
    companion.player = 1;
    companion.turbo = TurboMeter::kFull;
    PartyMember bearer = party[0];
    bearer.save.progress().relics.addLegend(1);
    bearer.turbo = TurboMeter::kFull;
    party = {companion, bearer};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, scenario.tower));
    constexpr s32 kRate = 30;
    for (s32 frame = 0; frame < kRate * 30 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / kRate, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    const LegendRite& rite = scene.bosses().legend();
    REQUIRE(rite.stage() == LegendRite::Stage::Carried);
    REQUIRE(rite.player() == 0);
    REQUIRE(scene.participants()[1].actor.player() == 0);
    REQUIRE(scene.runtime(0)->turbo.held() >= ComboMove::kMeterNeeded);
    REQUIRE(scene.runtime(1)->turbo.held() >= ComboMove::kMeterNeeded);
    const Vec3 across = scene.actor(1)->position() - scene.actor(0)->position();
    REQUIRE(glm::length(Vec2{across.x, across.z}) < ComboMove::kReach);
    REQUIRE(std::abs(across.y) < ComboMove::kRise);
    const Vec3 toCompanion{across.x, 0.0f, across.z};

    PlayScene::Inputs input{};
    input[0].combo = true;
    input[0].aimDirection = toCompanion;
    for (s32 frame = 0; frame < kRate; ++frame) {
        scene.update(1.0 / kRate, input);
        CHECK_FALSE(scene.runtime(0)->combo.active());
        CHECK_FALSE(scene.runtime(1)->combo.active());
    }
    REQUIRE(rite.stage() == LegendRite::Stage::Carried);

    input = {};
    input[1].combo = true;
    input[1].aimDirection = -toCompanion;
    scene.update(1.0 / kRate, input);
    CHECK(scene.runtime(1)->combo.role == ComboRole::Grabber);
    CHECK(scene.runtime(0)->combo.active());
}

TEST_CASE("the Peak's placed enemies stand during the entrance while nothing breeds or "
          "fights, and elsewhere they wait for it to end",
          "[game][screens][entrance][early-enemies][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELB2/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("LEVELS/LEVELB1/WORLDS.PS2");

    const bool early = GENERATE(true, false);
    CAPTURE(early);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName(early ? "B2" : "B1");
    REQUIRE(level.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.level()->earlyEnemies == early);
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.progress().health = 1000;
    const std::array party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.spawning());
    const usize waiting = scene.opponents().pendingPlacements();
    const PlayScene::Inputs still{};
    s32 frames = 0;
    for (; frames < 60 * 40 && scene.spawning(); ++frames) {
        scene.update(1.0 / 60.0, still);
        REQUIRE(scene.actor(0)->save().health() == 1000);
        for (usize g = 0; g < scene.generators().count(); ++g) {
            REQUIRE(scene.generators().bredOf(static_cast<s32>(g)) == 0);
        }
    }
    REQUIRE_FALSE(scene.spawning());
    REQUIRE(frames > 0);
    if (early) {
        CHECK(scene.opponents().pendingPlacements() < waiting);
    } else {
        CHECK(scene.opponents().pendingPlacements() == waiting);
    }
}

TEST_CASE("Garm's entrance rides to the boss camera without a floor detour or handoff cut",
          "[game][screens][camera][garm-arrival][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELH4/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GARM/ANIM.PS2");
    test::assetOrSkip("CRITTER/GARM.WAD");
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto chamber = levels.byName("H4");
    REQUIRE(chamber.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *chamber));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.progress().experience = levelExperience(99);
    save.progress().health = 10000;
    save.progress().inventory.addPowerup(powerup::kArmor, armor::kFireArmor, 0, kTimedArmor);
    const std::array party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.cameras().bossCameraOn());
    REQUIRE(scene.startCamera().active());
    REQUIRE(scene.startCamera().mode() == StartCamera::Mode::Legacy);

    const Vec3 attention = scene.cameras().bossCamera().attention();
    REQUIRE(glm::distance(scene.startCamera().attention(), attention) < 0.01f);
    WorldCamera before = scene.viewCamera();
    s32 updates = 0;
    for (s32 frame = 0; frame < rate * 30 && scene.spawning(); ++frame) {
        before = scene.viewCamera();
        scene.update(1.0 / rate, {});
        ++updates;
        if (scene.startCamera().active()) {
            REQUIRE(glm::distance(scene.startCamera().attention(), attention) < 0.01f);
        }
    }
    REQUIRE_FALSE(scene.spawning());
    const WorldCamera after = scene.viewCamera();
    CHECK(glm::distance(before.position, after.position) < StartCamera::kArrival + 0.01f);
    CHECK(glm::distance(before.forward(), after.forward()) < 0.02f);
    CHECK(after.position == scene.cameras().bossCamera().camera().position);

    const s32 wakes = rate == 30 ? 62 : 122;
    REQUIRE(updates < 2 * rate);
    REQUIRE_FALSE(scene.bosses().view().awake);
    WorldCamera previous = after;
    while (updates < wakes) {

        CHECK_FALSE(scene.bosses().view().awake);
        CHECK_FALSE(scene.cameras().bossSubject().engaged);
        CHECK(armorLeft(scene) == kTimedArmor);
        scene.update(1.0 / rate, {});
        ++updates;
        REQUIRE_FALSE(scene.spawning());
        CHECK(glm::distance(previous.forward(), scene.viewCamera().forward()) < 0.05f);
        CHECK(scene.viewCamera().position == scene.cameras().bossCamera().camera().position);
        previous = scene.viewCamera();
    }
    CHECK(scene.bosses().view().awake);
    CHECK(scene.cameras().bossSubject().engaged);

    CHECK(armorLeft(scene) == Approx(kTimedArmor - (3.0f / static_cast<f32>(rate))));
    scene.update(1.0 / rate, {});
    CHECK(armorLeft(scene) == Approx(kTimedArmor - (6.0f / static_cast<f32>(rate))));
}

TEST_CASE("a boss level's powerups run down three times as fast through its boss's death throes "
          "and stop once its death has played",
          "[game][screens][powerup-clock][boss-death][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::assetOrSkip("CRITTER/LICH.WAD");
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto crypt = levels.byName("G5");
    REQUIRE(crypt.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *crypt));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.progress().health = 9999;
    save.progress().inventory.addPowerup(powerup::kArmor, armor::kFireArmor, 0, kTimedArmor);
    const std::array party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / rate, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    CHECK(armorLeft(scene) == kTimedArmor);
    const f32 step = 1.0f / static_cast<f32>(rate);
    test::OpponentsSeam(scene).wakeBoss();
    scene.update(1.0 / rate, still);
    REQUIRE(scene.bosses().view().engaged);
    CHECK(armorLeft(scene) == Approx(kTimedArmor - 3 * step));
    EnemyHit slay;
    slay.damage = 100000.0f;
    slay.player = 0;
    test::OpponentsSeam(scene).hurtBoss(slay);
    REQUIRE(scene.bosses().fighter().dying());

    s32 throes = 0;
    s32 spent = 0;
    for (s32 i = 0; i < rate * 20 && scene.bosses().present(); ++i) {
        const f32 before = armorLeft(scene);
        scene.update(1.0 / rate, still);
        const bool played = scene.bosses().view().deathPlayed;
        throes += played ? 0 : 1;
        if (armorLeft(scene) != before) {
            ++spent;
            CHECK(before - armorLeft(scene) == Approx(3 * step).margin(1e-4));
        }
        CHECK((armorLeft(scene) != before) == !played);
    }
    REQUIRE_FALSE(scene.bosses().present());
    CHECK(spent == throes);

    CHECK(spent == (rate == 30 ? 268 : 536));
    const f32 gone = armorLeft(scene);
    for (s32 i = 0; i < rate; ++i) {
        scene.update(1.0 / rate, still);
    }
    CHECK(armorLeft(scene) == gone);
    scene.close();
}

TEST_CASE("a level's powerup is worn through the update its time runs out in",
          "[game][screens][powerup-clock][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto town = levels.byName("G1");
    REQUIRE(town.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *town));
    REQUIRE(world.level()->bossType < 0);
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;

    constexpr f32 kPaceAdd = 0.5f;
    CharacterSave save;
    save.progress().inventory.addPowerup(powerup::kSpeed, 0, kPaceAdd, 1.0f);
    const std::array party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / rate, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    const auto wearing = [&scene] {
        return std::ranges::any_of(
            scene.actor(0)->save().progress().inventory.powerups,
            [](const PowerupSlot& slot) { return slot.held() && slot.kind == powerup::kSpeed; });
    };
    REQUIRE(wearing());

    f32 worn = 0;
    bool ranOut = false;
    for (s32 i = 0; i < 2 * rate && !ranOut; ++i) {
        scene.update(1.0 / rate, still);
        if (wearing()) {
            worn = scene.actor(0)->speed();
            continue;
        }
        ranOut = true;
        CHECK(scene.actor(0)->speed() == worn);
        scene.update(1.0 / rate, still);
        CHECK(scene.actor(0)->speed() == Approx(worn - kPaceAdd));
    }
    REQUIRE(ranOut);
    scene.close();
}

TEST_CASE("Lich entrance uses its authored camera and seals the walkway before waking",
          "[screens][lich-entrance][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    const auto scenario =
        Scenario::load(test::dataDirectory().parent_path() / "tests/scenarios/level-g5-lich.json");
    const s32 rate = GENERATE(30, 60);
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("G5");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, scenario.partyMembers(), scenario.tower));
    const auto* start = world.startPoint(0);
    REQUIRE(start);
    CHECK(scene.actor(0)->position().x == Approx(start->position.x));
    CHECK(scene.actor(0)->position().z == Approx(start->position.z));
    REQUIRE(scene.startCamera().active());
    REQUIRE(world.entranceCamera());
    CHECK(scene.viewCamera().position == world.entranceCamera()->position);

    CHECK(scene.cameras().bossCamera().pitch() == Approx(0.4363321f).margin(0.001f));
    CHECK_FALSE(scene.bosses().view().awake);
    constexpr usize kBlade = 337;
    REQUIRE(world.layout().objects()[kBlade].name == "G5BLADE");
    const f32 bladeStart = world.scene().worldTransform(kBlade)[3].y;
    WorldCamera before = scene.viewCamera();
    for (s32 frame = 0; frame < rate * 30 && awaitingEntrance(scene); ++frame) {
        before = scene.viewCamera();
        scene.update(1.0 / rate, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    CHECK(glm::distance(before.position, scene.viewCamera().position) < 0.5f);
    CHECK(glm::distance(before.forward(), scene.viewCamera().forward()) < 0.05f);
    CHECK_FALSE(scene.bosses().view().awake);

    PlayScene::Inputs walk{};
    walk[0].move = {{0, -1}, 1};
    for (s32 frame = 0; frame < rate * 6; ++frame) {
        scene.update(1.0 / rate, walk);
    }
    CAPTURE(scene.actor(0)->position().z, world.scene().worldTransform(kBlade)[3].y);
    CHECK(world.triggers().opened(kBlade));
    CHECK(world.scene().worldTransform(kBlade)[3].y < bladeStart - 10);
    CHECK(scene.actor(0)->position().z < 63);
    CHECK_FALSE(scene.bosses().view().awake);

    walk[0].move = {{0, 1}, 1};
    for (s32 frame = 0; frame < rate * 15 && !scene.bosses().view().awake; ++frame) {
        before = scene.viewCamera();
        scene.update(1.0 / rate, walk);
    }
    CAPTURE(scene.actor(0)->position().x, scene.actor(0)->position().y,
            scene.actor(0)->position().z, scene.actor(0)->radius(), scene.actor(0)->speed());
    CHECK(scene.bosses().view().awake);
    CHECK(glm::distance(before.forward(), scene.viewCamera().forward()) < 0.1f);
}
