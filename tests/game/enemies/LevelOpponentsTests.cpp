#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/audio/AudioMixer.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Strings.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/ApproximateLength.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/world/SampleLevel.h"
#include "engine/world/TreeModel.h"
#include "engine/world/WorldAnimator.h"
#include "engine/world/WorldCamera.h"
#include "engine/world/WorldCollision.h"
#include "engine/world/WorldLighting.h"

#include "FakeMechanic.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "fixtures/NativeSoundBank.h"
#include "game/audio/SceneSoundEvents.h"
#include "game/bosses/LegendItems.h"
#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/BodyContact.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/EffectFlags.h"
#include "game/combat/PowerupFlags.h"
#include "game/critters/Combatant.h"
#include "game/critters/CombatantFixture.h"
#include "game/critters/CombatantKind.h"
#include "game/critters/CritterStatues.h"
#include "game/critters/HeadedBodyFixture.h"
#include "game/enemies/BomberTestSupport.h"
#include "game/enemies/DeathTestSupport.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/EnemyMind.h"
#include "game/enemies/LevelOpponents.h"
#include "game/enemies/ScriptedOpponents.h"
#include "game/enemies/StandOffTestSupport.h"
#include "game/hud/HelpMessages.h"
#include "game/level/BossKinds.h"
#include "game/level/ImportedLevel.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelFixtures.h"
#include "game/level/LevelWorld.h"
#include "game/level/SafeRocks.h"
#include "game/level/ScriptedFixtures.h"
#include "game/mechanics/MechanicCatalog.h"
#include "game/mechanics/MechanicsFacade.h"
#include "game/party/BodyCollision.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/PlayerHealth.h"
#include "game/party/ScriptedAttacks.h"
#include "game/party/TargetAssist.h"
#include "game/players/PlayerAnimator.h"
namespace {
using namespace gdl;
using namespace gdl::game;

s32 firstStandingGenerator(const Generators& generators) {
    for (s32 id = 0; static_cast<usize>(id) < generators.count(); ++id) {
        if (generators.standing(id)) {
            return id;
        }
    }
    return -1;
}

void writeMeleeEnemy(const std::filesystem::path& root, s32 kind) {
    const std::string prefix{enemyKind(kind).prefix};
    const auto archive = root / "MONSTERS" / prefix;
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":")" + prefix + R"(1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":2,"rate":30},
                     {"name":"ATTACK1","frames":3,"rate":30},
                     {"name":"ATTACK1R","frames":2,"rate":30},
                     {"name":"ATTACK3","frames":3,"rate":30},
                     {"name":"ATTACK3R","frames":2,"rate":30},
                     {"name":"HIT1","frames":10,"rate":30},
                     {"name":"HIT2","frames":10,"rate":30}]}]})");
}

/** An imported level that may sound the swarm's melee itself, keeping the kind and tier of
 * each blow it is asked about. */
class MeleeSoundingLevel final : public ImportedLevel {
public:
    bool owns = false;
    std::vector<std::pair<s32, s32>> asked;
    void capturePresentation() override {}
    void update(f32 /*seconds*/, bool /*timeStopped*/) override {}
    void draw(RenderDevice& /*device*/, const Mat4& /*clip*/, const WorldCamera& /*camera*/,
              TreeModel::Pass /*pass*/, f32 /*presentationAlpha*/) const override {}
    bool playEnemyMelee(s32 kind, s32 tier) override {
        asked.emplace_back(kind, tier);
        return owns;
    }
};

TEST_CASE("opponent snapshots take block-provoking attacks from each player's active figure",
          "[level-opponents][critter-block][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(3, {}, nullptr, {}, 0);
    players[1].actor.spawn(1, {}, nullptr, {}, 0);
    players[1].figure = PlayerFigure::load(device, root, players[1].actor.save(), Entrance::Skip);
    REQUIRE(players[1].figure);
    auto views = LevelOpponents::enemyViews(players);
    REQUIRE(views.size() == 2);
    CHECK_FALSE(views[0].blockableAttack); // no figure means no active attack
    CHECK_FALSE(views[1].blockableAttack); // READY is not a provoking action
    players[1].figure->animate(0, 2, 1.0f / 30, PlayerDeed::StrongAttack);
    REQUIRE(players[1].figure->animator().action() == PlayerAnimator::Action::StrongThrow);
    views = LevelOpponents::enemyViews(players);
    CHECK(views[0].player == 3);
    CHECK_FALSE(views[0].blockableAttack);
    CHECK(views[1].player == 1);
    CHECK(views[1].blockableAttack);
    players[1].life = PlayerLife::Dying;
    players[1].figure->animate(0, 2, 1.0f / 30, PlayerDeed::Die);
    REQUIRE(players[1].figure->animator().dying());
    views = LevelOpponents::enemyViews(players);
    CHECK(views[1].hidden);
    CHECK_FALSE(views[1].blockableAttack);
}

TEST_CASE("battlefield entrance tower placements keep their stationary archer algorithm",
          "[level-opponents][battlefield-archer][assets]") {
    const auto* name = GENERATE("H1", "H3");
    const auto root =
        test::assetOrSkip("LEVELS/LEVELH1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip(std::string{"LEVELS/LEVEL"} + name + "/WORLDS.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName(name)));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    const Vec3 perch = std::string_view{name} == "H1" ? Vec3{56.875f, 20.125f, 41.5f}
                                                      : Vec3{17.25f, 6.484375f, 58.125f};
    const auto& enemies = opponents.enemies();
    const auto nearby = enemies.within(perch, 2);
    REQUIRE(nearby.size() == 1);
    CHECK(enemies.kindOf(nearby.front()) == 19);
    CHECK(enemies.variantOf(nearby.front()) == kArcherStrength);
    CHECK(enemies.algorithmOf(nearby.front()) == kThrowWay);
    CHECK_FALSE(enemies.bred(nearby.front()));
    opponents.close();
}

TEST_CASE("the live Dragon encounter borrows its death skin from the stage texture context",
          "[native-assets][combatant-bindings][assets]") {
    const auto root = test::assetOrSkip("CRITTER/DRAGON.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("B6");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, {});
    Bosses& boss = opponents.bosses();
    REQUIRE(boss.present());
    REQUIRE(boss.position() != nullptr);
    // Off its mark: a party measured nought out along the ground wakes nobody (CritterBossAI).
    const std::array players{EnemyView{0, *boss.position() + Vec3{0, 0, 10}, 1, 6}};
    for (s32 step = 0; step < 600 && !boss.view().awake; ++step) {
        boss.update(2, 1.0f / 30, players);
    }
    REQUIRE(boss.view().awake);
    EnemyHit lethal;
    lethal.damage = 1000000;
    REQUIRE(boss.hurt(lethal) > 0);
    REQUIRE_FALSE(boss.view().alive);
    const auto first = world.textures().find("LAVA00");
    REQUIRE(first);
    const Texture* expected = &world.textures().texture(device, *first);
    bool seen = false;
    // The death move's second SFXX cue starts LAVA00 at authored frame 102.
    for (s32 step = 0; step < 180 && !seen; ++step) {
        boss.update(2, 1.0f / 30, players);
        device.draws.clear();
        boss.draw(device, Mat4{1}, {});
        seen = std::ranges::any_of(
            device.draws, [&](const auto& draw) { return draw.state.maskedTexture == expected; });
    }
    CHECK(seen);
    opponents.close(); // release the borrowers before the stage's GPU textures
}

TEST_CASE("live level rosters select the gargoyle form for statues actors and death rewards",
          "[native-assets][combatant-bindings][level-opponents][assets]") {
    const auto root = test::assetOrSkip("WDATA/MOUNT.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    for (const auto* name : {"A1", "B1", "C1", "G1"}) {
        CAPTURE(name);
        const auto ref = catalog.byName(name);
        REQUIRE(ref);
        LevelWorld world;
        REQUIRE(world.load(device, root, *ref));
        REQUIRE(world.level() != nullptr);
        const auto& roster = world.level()->enemies;
        const auto entry = std::ranges::find(roster, kGargoyleEnemyKind, &LevelEnemy::kind);
        REQUIRE(entry != roster.end());
        REQUIRE_FALSE(entry->form.empty());
        ItemArchive weapons;
        EffectTrees effects;
        LevelSoundscape audio;
        LevelOpponents opponents;
        opponents.open({device, world, weapons, effects, audio, root, 1}, {});
        auto& population = opponents.critters();
        ItemArchive* statueArchive = population.archiveFor(CombatantKind::Gargoyle);
        REQUIRE(statueArchive != nullptr);
        const auto id = population.spawnGargoyle({}, 0);
        REQUIRE(id);
        CHECK(population.archiveOf(*id) == statueArchive);
        const std::string form = population.formOf(*id);
        const std::string expected = normalizeAssetName(entry->form);
        CHECK(form == expected);
        REQUIRE(population.dataOf(*id) != nullptr);
        CHECK(population.dataOf(*id)->name() == "GAR_" + expected);
        EnemyHit hit;
        hit.damage = 1000000;
        REQUIRE(population.hurt(*id, hit) > 0);
        bool killed = false;
        for (const auto& loss : population.takeLosses()) {
            if (loss.critter == *id && loss.killed) {
                CHECK(loss.form == expected);
                killed = true;
            }
        }
        CHECK(killed);
        opponents.close();
    }
}

TEST_CASE("a level gargoyle's fireball never lands on a reflective shield's wearer",
          "[level-opponents][gargoyle][reflective-shield][assets]") {
    // The courtyard, a gargoyle stood twenty-five ahead and turned to face the entrance
    // player: its breath lands for five as always, its fireball (twenty) turns back at the
    // shield the whole way through the level's update, with its collision and stops.
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("CRITTER/GAR_EAGL.WAD");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("A1")));
    REQUIRE(world.startPoint(0));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    const Vec3 start = world.startPoint(0)->position;
    players[0].actor.spawn(0, {}, nullptr, start, 0.0f);
    players[0].actor.save().progress().inventory.addPowerup(powerup::kArmor, armor::kReflect, 0, 1);
    LevelFixtures fixtures;
    fixtures.bind({device, world, weapons, effects, audio, 1});
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1, true}, players);
    const Vec3 spot = start + players[0].actor.facing() * 25.0f;
    const auto floor = world.collision().floorAt(spot + Vec3{0, 2, 0}, 4, 6);
    REQUIRE(floor.has_value());
    const auto id =
        opponents.critters().spawnGargoyle(Vec3{spot.x, floor->y, spot.z}, std::numbers::pi_v<f32>);
    REQUIRE(id.has_value());
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.legend = [](const LegendEvent&) {};
    events.shake = [] {};
    events.help = [](s32, usize) { return false; };
    events.destroyedGenerator = [](s32) {};
    std::map<f32, s32> hurts;
    events.hurt = [&](usize, f32 amount, HurtKind, bool, const PlayerImpact&) { ++hurts[amount]; };
    s32 throws = 0;
    std::string last;
    for (s32 frame = 0; frame < 900 && throws < 2; ++frame) {
        opponents.update(1, 1.0f / 60, players, fixtures.obstacles(), host, host, host,
                         fixtures.missileStops(), fixtures.critterObstacles());
        const std::string move{opponents.critters().moveOf(*id)};
        if (last != move) {
            throws += move == "FBALL" ? 1 : 0;
            last = move;
        }
    }
    // The second throw's flight and return.
    for (s32 frame = 0; frame < 240; ++frame) {
        opponents.update(1, 1.0f / 60, players, fixtures.obstacles(), host, host, host,
                         fixtures.missileStops(), fixtures.critterObstacles());
    }
    REQUIRE(throws == 2);
    bool breathed = false;
    for (const auto& [amount, count] : hurts) {
        CAPTURE(amount, count);
        CHECK(amount < 10.0f);
        breathed = breathed || (amount > 4.0f && amount <= 5.0f);
    }
    CHECK(breathed);
    opponents.close();
}

TEST_CASE("courtyard grunts approach the entrance player", "[courtyard-grunt][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("A1")));
    REQUIRE(world.startPoint(0));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, world.startPoint(0)->position, 0);
    LevelFixtures fixtures;
    fixtures.bind({device, world, weapons, effects, audio, 1});
    LevelOpponents opponents;
    // Match PlayScene: distant placements wait to be seen instead of filling
    // the swarm pool before the entrance generators get their first update.
    opponents.open({device, world, weapons, effects, audio, root, 1, true}, players);
    auto& enemies = opponents.enemies();
    REQUIRE(opponents.pendingPlacements() > 0);
    REQUIRE(world.level());
    s32 initialAlive = 0;
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        initialAlive += enemies.alive(id) ? 1 : 0;
    }
    REQUIRE(initialAlive < world.level()->maxEnemies);
    auto views = LevelOpponents::enemyViews(players);
    views[0].level = 99; // the courtyard scenario's knight
    std::vector<s32> entranceGrunts;
    ViewVolume overhead;
    overhead.position = views[0].position + Vec3{0, 80, 0};
    overhead.forward = {0, -1, 0};
    overhead.up = {0, 0, 1};
    // Exercise the real generator, native animation and level collision path. Previously
    // these two algorithm-14 births circled 15/22 units away, despite targeting the player.
    for (s32 frame = 0; frame < 180; ++frame) {
        opponents.watch(overhead, views[0].position);
        opponents.generators().update(2, enemies, views, fixtures.obstacles());
        for (s32 id = 0; id < Enemies::kMost; ++id) {
            if (enemies.alive(id) && enemies.kindOf(id) == kGruntKind && enemies.bred(id) &&
                enemies.algorithmOf(id) == kZigZagWay &&
                glm::distance(enemies.positionOf(id), views[0].position) < 30 &&
                std::ranges::find(entranceGrunts, id) == entranceGrunts.end()) {
                entranceGrunts.push_back(id);
                CHECK(enemies.memoryOf(id).zigZag.side != 0);
            }
        }
        auto obstacles = opponents.generators().enemyObstacles();
        const auto fixturesObstacles = fixtures.obstacles();
        obstacles.insert(obstacles.end(), fixturesObstacles.begin(), fixturesObstacles.end());
        enemies.update(2, 1.0f / 30, views, obstacles);
    }
    REQUIRE(entranceGrunts.size() == 2);
    for (const s32 id : entranceGrunts) {
        INFO("grunt " << id);
        CHECK(enemies.targetOf(id) == 0);
        const Vec3 separation = enemies.positionOf(id) - views[0].position;
        const f32 contactRadius = views[0].width() + enemies.radiusOf(id) + 0.5f;
        // Contact cancels the approaching step. The feet may stop one native
        // movement step outside the cylinder, not at an arbitrary 3D distance.
        const f32 step = 2 * enemies.paceOf(kGruntKind);
        CHECK(glm::length(Vec2{separation.x, separation.z}) <= contactRadius + step);
    }
    const auto blows = enemies.takeBlows();
    CHECK(std::ranges::count_if(blows, [](const EnemyBlow& blow) {
              return blow.player == 0 && blow.kind == kGruntKind && blow.damage > 0;
          }) >= 2);
}

TEST_CASE("enemy views preserve the player's native collision centre independently of height",
          "[level-opponents][multiplayer][enemy-sight]") {
    ClassStats stats;
    stats.height = 10;
    stats.collisionY = 2;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(3, {}, &stats, {1, 40, 3}, 0);
    const auto views = LevelOpponents::enemyViews(players);
    REQUIRE(views.size() == 1);
    CHECK(views[0].player == 3);
    CHECK(views[0].position == Vec3{1, 40, 3});
    CHECK(views[0].height == 10);
    REQUIRE(views[0].collisionHeight);
    CHECK(*views[0].collisionHeight == 2);
}

TEST_CASE("an archer's world hit detonates explosive scenery once without player credit",
          "[level-opponents][projectile-impact][world-destruction][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    const auto stage = test::sampleLevel("enemy-world-shot");
    writeTextFile(stage / "world.json", R"({"objects":[
        {"name":"WALL","position":[0,0,0],"next":-1,"child":-1,
         "flags":327682}]})");
    writeTextFile(stage / "collision.json", R"({"objects":[{"object":0,
        "normals":[0,0,-1],"vertices":[-100,-100,12,100,-100,12,0,100,12]}]})");
    test::FakeRenderDevice device;
    LevelWorld world;
    LevelRef level;
    level.name = "test";
    level.items = "missing";
    REQUIRE(world.load(device, stage, level));
    constexpr s32 kCart = 0;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 25}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 1, {}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    REQUIRE(
        opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind, .tier = 4, .algorithm = 23}, {}));
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) { FAIL("world hits do not award player credit"); };
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    for (s32 frame = 0; frame < 180 && world.scene().objectVisible(kCart); ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    CHECK_FALSE(world.scene().objectVisible(kCart));
    CHECK_FALSE(world.collision().solid(kCart));
    const auto explosions = world.takeWorldExplosions();
    REQUIRE(explosions.size() == 1);
    // WorldObjectExplode takes the point the shot's sweep met the face at (0x800967F0).
    CHECK(explosions.front().z == Catch::Approx(12.0f));
    CHECK(world.takeWorldExplosions().empty());
    opponents.close();
}

TEST_CASE("Levitation avoids low enemy melee but not tall enemies or disabled protection",
          "[level-opponents][enemy-melee][damage]") {
    const s32 kind = GENERATE(kRatKind, kGruntKind);
    const bool levitating = GENERATE(false, true);
    const auto root = test::scratchDirectory("enemy-melee-low");
    writeMeleeEnemy(root, kind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(2, {}, nullptr, Vec3{0, 0, 2}, 0);
    auto& progress = players[0].actor.save().progress();
    progress.health = 1000;
    progress.inventory.addPowerup(powerup::kSpecial, powerup::kLevitation, 0, 60);
    progress.inventory.powerups[0].on = levitating;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    // This contact test has no level geometry; do not probe the unloaded world's floor.
    opponents.enemies().open(device, root, nullptr, 1, {}, 1);
    REQUIRE(opponents.enemies().loadKind(kind));
    REQUIRE(opponents.enemies().spawn(EnemySpawn{.kind = kind, .tier = 1, .placed = true}, {}));
    PlayerHealth health;
    PlayerHealth::Events healthEvents;
    healthEvents.sound = [](std::string_view) {};
    healthEvents.cry = [](std::string_view) {};
    healthEvents.named = [](std::string_view, f32) {};
    usize contacts = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [&](usize i, f32 amount, HurtKind hurt, bool directed, const PlayerImpact& hit) {
        CHECK(i == 0);
        CHECK(((hit.flags & damage::kLow) != 0) == (kind == kRatKind));
        CHECK(((hit.flags & damage::kKnockBack) != 0) == (kind == kGruntKind && contacts == 7));
        health.hurt(players[i], amount, hurt,
                    directed ? HurtSource::Directed : HurtSource::Undirected, {}, healthEvents,
                    hit);
        ++contacts;
    };
    for (s32 frame = 0; frame < 300 && contacts < 8; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE(contacts == 8);
    if (kind == kRatKind && levitating) {
        CHECK(progress.health == 1000);
        CHECK(players[0].hitFlashTicks == 0);
        CHECK(players[0].painOwed == 0);
    } else {
        CHECK(progress.health < 1000);
    }
    opponents.close();
}

TEST_CASE("Hand of Death and Health Vamp return melee without player pain or kill credit",
          "[level-opponents][enemy-melee][damage]") {
    // GUNE5D 8004DF58: A1E returns physical damage; A20 returns magic damage and
    // calls heal_player (800784E0). Both use player -1 and StartGemFX(col_pos, 1).
    const u32 flags = GENERATE(0x200000U, 0x400000U);
    const bool enabled = GENERATE(false, true);
    const s32 startingHealth = GENERATE(450, 499, 550);
    const f32 damageScale = GENERATE(1.0f, 10.0f);
    const auto root = test::scratchDirectory("enemy-melee-gems");
    writeMeleeEnemy(root, kGruntKind);
    const auto gem = root / "gem";
    std::filesystem::create_directories(gem);
    for (const auto* file : {"objects.json", "textures.json", "body.obj", "skin.png"}) {
        std::filesystem::copy_file(root / "MONSTERS/GRU" / file, gem / file,
                                   std::filesystem::copy_options::overwrite_existing);
    }
    writeTextFile(gem / "animations.json", R"({"trees":[{"name":"GETGEMORANGE",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"FLASH","frames":30,"rate":30}]}]})");
    test::convertModelFixture(gem);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.powerups().load(gem));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(0, {}, nullptr, {100, 0, 100}, 0);
    ClassStats stats;
    stats.height = 6;
    stats.collisionY = 4;
    players[1].actor.spawn(2, {}, &stats, {0, 0, 2}, 0);
    auto& progress = players[1].actor.save().progress();
    progress.health = startingHealth;
    progress.inventory.addPowerup(powerup::kSpecial, flags, 0, 60);
    progress.inventory.powerups[0].on = enabled;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    // Test flinching versus magical knockdown, then lethal returns. The world's player
    // level must not scale an uncredited return from a level-one recipient.
    opponents.enemies().open(device, root, nullptr, 2, {.damage = damageScale, .playerLevel = 50},
                             1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    const auto enemy =
        opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind, .tier = 3, .placed = true}, {});
    REQUIRE(enemy);
    const f32 enemyHealth = opponents.enemies().healthOf(*enemy);
    PlayerHealth health;
    PlayerHealth::Events healthEvents;
    healthEvents.sound = [](std::string_view) {};
    healthEvents.cry = [](std::string_view) {};
    healthEvents.named = [](std::string_view, f32) {};
    usize damageEvents = 0;
    usize rewards = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [&](s32, s32, bool) { ++rewards; };
    events.hurt = [&](usize i, f32 amount, HurtKind hurt, bool directed, const PlayerImpact& hit) {
        CHECK(i == 1);
        if (amount > 0) {
            ++damageEvents;
        }
        health.hurt(players[i], amount, hurt,
                    directed ? HurtSource::Directed : HurtSource::Undirected, {}, healthEvents,
                    hit);
    };
    for (s32 frame = 0;
         frame < 120 && damageEvents == 0 && opponents.enemies().healthOf(*enemy) == enemyHealth;
         ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    CHECK(rewards == 0);
    CHECK(players[0].actor.save().health() == 500);
    if (enabled) {
        CHECK(damageEvents == 0);
        CHECK(opponents.enemies().healthOf(*enemy) ==
              Catch::Approx(enemyHealth - 15 * damageScale));
        const auto healing = static_cast<s32>(15 * damageScale);
        const s32 healed =
            startingHealth < 500 ? std::min(startingHealth + healing, 500) : startingHealth;
        CHECK(progress.health == (flags == 0x400000U ? healed : startingHealth));
        if (damageScale == 1) {
            REQUIRE(opponents.enemies().animatorOf(*enemy) != nullptr);
            CHECK(opponents.enemies().animatorOf(*enemy)->action() ==
                  (flags == 0x400000U ? EnemyAction::HitReact2 : EnemyAction::HitReact1));
        }
        CHECK(players[1].hitFlashTicks == 0);
        CHECK(players[1].painOwed == 0);
        REQUIRE(effects.count() == 1);
        CHECK(effects.effect(0).name == "GETGEMORANGE");
        CHECK(effects.effect(0).position == Vec3{0, 4, 2});
        CHECK(effects.effect(0).archive == &world.powerups());
    } else {
        CHECK(damageEvents == 1);
        CHECK(opponents.enemies().healthOf(*enemy) == enemyHealth);
        CHECK(progress.health < startingHealth);
        CHECK(effects.count() == 0);
    }
    opponents.close();
    CHECK(effects.count() == 0);
}

TEST_CASE("a Health Vamp's healing at the top level stops at 9999",
          "[level-opponents][enemy-melee][health-limit]") {
    // 8004DF58 heals the wearer through heal_player (8004E19C), whose most stops at the limit.
    const auto [ticks, seconds] = GENERATE(std::pair{2, 1.0f / 30}, std::pair{1, 1.0f / 60});
    CAPTURE(ticks);
    const auto root = test::scratchDirectory("enemy-melee-vamp-limit");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    ClassStats stats;
    stats.height = 6;
    stats.collisionY = 4;
    players[0].actor.spawn(2, {}, &stats, {0, 0, 2}, 0);
    auto& progress = players[0].actor.save().progress();
    progress.experience = levelExperience(kMaxLevel);
    progress.health = kHealthLimit - 5;
    progress.inventory.addPowerup(powerup::kSpecial, powerup::kHealthVamp, 0, 60);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 2, {}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    const auto enemy =
        opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind, .tier = 3, .placed = true}, {});
    REQUIRE(enemy);
    const f32 enemyHealth = opponents.enemies().healthOf(*enemy);
    usize damageEvents = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [&](usize, f32 amount, HurtKind, bool, const PlayerImpact&) {
        damageEvents += amount > 0 ? 1 : 0;
    };
    for (s32 frame = 0; frame < 240 && opponents.enemies().healthOf(*enemy) == enemyHealth;
         ++frame) {
        opponents.update(ticks, seconds, players, {}, host, host, host);
    }
    // The blow went back to the grunt, and its fifteen healed only the five that were missing.
    REQUIRE(opponents.enemies().healthOf(*enemy) < enemyHealth);
    CHECK(damageEvents == 0);
    CHECK(progress.health == kHealthLimit);
    opponents.close();
}

TEST_CASE("an imported level that sounds an enemy's melee itself makes the hurt a plain blow",
          "[level-opponents][enemy-melee][imported-opponent-cues]") {
    const bool owned = GENERATE(false, true);
    const auto root = test::scratchDirectory("enemy-melee-imported");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    auto imported = std::make_shared<MeleeSoundingLevel>();
    imported->owns = owned;
    CollisionTriangle floor;
    floor.normal = {0, 1, 0};
    floor.vertices = {{{-100, 0, -100}, {0, 0, 100}, {100, 0, -100}}};
    floor.objectFlags = 4;
    WorldCollision collision;
    collision.build({floor});
    LevelWorld world;
    LevelRef ref;
    ref.realmId = -1;
    ref.name = "n64:imported-melee";
    const bool loaded = world.loadImported(
        device, {}, ref, WorldLayout::fromDecoded({}, {}, {-100, 0, -100}, {100, 20, 100}),
        std::move(collision), imported);
    REQUIRE(loaded);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(2, {}, nullptr, Vec3{0, 0, 2}, 0);
    players[0].actor.save().progress().health = 1000;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 1, {}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    REQUIRE(
        opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind, .tier = 1, .placed = true}, {}));
    std::vector<HurtKind> hurts;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [&](usize i, f32 /*amount*/, HurtKind hurt, bool directed,
                      const PlayerImpact& /*impact*/) {
        CHECK(i == 0);
        CHECK(directed);
        hurts.push_back(hurt);
    };
    for (s32 frame = 0; frame < 300 && hurts.size() < 2; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    // A grunt's blow sounds S_PLYRDMG5 and so hurts quietly, unless the level sounded it.
    REQUIRE(hurts.size() == 2);
    CHECK(hurts == std::vector(2, owned ? HurtKind::Blow : HurtKind::QuietBlow));
    CHECK(imported->asked == std::vector(2, std::pair{kGruntKind, 1}));
    opponents.close();
}

TEST_CASE("enemy melee plays a dedicated impact on each contact including warded blows",
          "[level-opponents][enemy-melee][assets]") {
    const auto assets = test::assetOrSkip("audio/COMMON.vbk").parent_path().parent_path();
    const bool warded = GENERATE(false, true);
    const s32 tier = GENERATE(1, 3);
    const auto root = test::scratchDirectory("enemy-impact-sound");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    AudioMixer mixer(48000);
    SoundPlayer sound(mixer);
    LevelSoundscape audio;
    audio.open(assets, &sound, nullptr);
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(2, {}, nullptr, {0, 0, 2}, 0);
    auto& progress = players[0].actor.save().progress();
    progress.health = 1000;
    progress.inventory.addPowerup(powerup::kSpecial, powerup::kHandOfDeath, 0, 60);
    progress.inventory.powerups[0].on = warded;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 1, {.health = 100}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    REQUIRE(opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind, .tier = tier, .placed = true},
                                      {}));
    PlayerHealth health;
    PlayerHealth::Events healthEvents;
    healthEvents.sound = [](std::string_view) { FAIL("The impact was already sounded"); };
    healthEvents.cry = [](std::string_view) { FAIL("Melee mode zero must not cry out"); };
    healthEvents.named = [](std::string_view, f32) {};
    usize contacts = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [&](usize i, f32 amount, HurtKind hurt, bool directed, const PlayerImpact& hit) {
        CHECK(i == 0);
        CHECK(hurt == HurtKind::QuietBlow);
        ++contacts;
        health.hurt(players[i], amount, hurt,
                    directed ? HurtSource::Directed : HurtSource::Undirected, {}, healthEvents,
                    hit);
    };
    for (s32 frame = 0; frame < 300 && sound.voiceCount() < 2; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE(sound.voiceCount() == 2);
    CHECK(contacts == (warded ? 0 : 2));
    std::array<f32, 8192> samples{};
    mixer.mix(samples);
    CHECK(std::ranges::any_of(samples, [](f32 value) { return value != 0; }));
    opponents.close();
    audio.close();
    mixer.mix(samples); // Drain the stopped streams' fade-out before retiring their voices.
    sound.update();
    CHECK(sound.voiceCount() == 0);
}

TEST_CASE("ordinary aimed shots break Garm's limbs and spawn brood in his actual arena",
          "[level-opponents][garm][boss-kinds][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELH4/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GARM/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GRM/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("H4")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, {});
    auto& boss = opponents.bosses();
    REQUIRE(boss.present());
    REQUIRE(boss.position());
    boss.wake();
    const Vec3 origin = *boss.position() + Vec3{0, 3, 35};
    const auto targets = boss.targets();
    const auto aim = TargetAssist::select(origin, Vec3{0, 0, -1}, targets, 100);
    REQUIRE(aim);
    PlayerMissiles missiles;
    MissileLaunch launch;
    launch.position = origin;
    launch.velocity = TargetAssist::velocity(origin, *aim, 60, MissileSpec::of(0).weight);
    launch.spec = &MissileSpec::of(0);
    launch.damage = 1000;
    REQUIRE(missiles.launch(launch));
    for (s32 step = 0; step < 180 && missiles.count() > 0; ++step) {
        missiles.update(1.0f / 60, &world.collision(), targets);
    }
    const auto impacts = missiles.takeImpacts();
    REQUIRE(impacts.size() == 1);
    CAPTURE(*aim, impacts[0].target, impacts[0].node);
    REQUIRE(impacts[0].target == Bosses::kTargetId);
    REQUIRE(impacts[0].node >= 0);
    EnemyHit hit;
    hit.damage = impacts[0].damage;
    hit.node = impacts[0].node;
    boss.hurt(hit);
    const auto& enemies = opponents.enemies();
    const usize before = enemies.count();
    std::array<u64, Enemies::kMost> lifetimes{};
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        lifetimes[static_cast<usize>(id)] = enemies.alive(id) ? enemies.instanceOf(id) : 0;
    }
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    for (s32 frame = 0; frame < 300 && enemies.count() == before; ++frame) {
        opponents.update(2, 1.0f / 30, {}, {}, host, host, host);
        effects.update(1.0f / 30);
    }
    REQUIRE(enemies.count() == before + 2);
    // BossGenerateEnemy: two tier-three brood, three units out at a quarter turn apart, from
    // where the break shot's sweep first met the floor.
    std::vector<s32> brood;
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        if (enemies.alive(id) && enemies.instanceOf(id) != lifetimes[static_cast<usize>(id)]) {
            brood.push_back(id);
        }
    }
    REQUIRE(brood.size() == 2);
    struct Body {
        Vec3 position;
        f32 yaw;
    };
    constexpr std::array<Body, 2> kBrood{{
        {Vec3{10.379493713f, -0.046875f, 5.276125908f}, 1.029741526f},
        {Vec3{6.26287508f, -0.046875f, 6.302502632f}, -0.541054785f},
    }};
    for (usize i = 0; i < brood.size(); ++i) {
        const s32 id = brood[i];
        CAPTURE(i, id);
        CHECK(enemies.kindOf(id) == kGarmBroodKind);
        CHECK(enemies.tierOf(id) == 3);
        CHECK(enemies.positionOf(id).x == Catch::Approx(kBrood[i].position.x).margin(1e-3));
        CHECK(enemies.positionOf(id).y == Catch::Approx(kBrood[i].position.y).margin(1e-3));
        CHECK(enemies.positionOf(id).z == Catch::Approx(kBrood[i].position.z).margin(1e-3));
        CHECK(enemies.yawOf(id) == Catch::Approx(kBrood[i].yaw).margin(1e-4));
    }
    CHECK(enemies.yawOf(brood[0]) - enemies.yawOf(brood[1]) ==
          Catch::Approx(std::numbers::pi_v<f32> / 2).margin(1e-4));
    opponents.close();
}

TEST_CASE("Garm's death effects play once at their native cue frames and hold through victory",
          "[level-opponents][garm][garm-death][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELH4/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("CRITTER/GARM.WAD");
    test::assetOrSkip("MONSTERS/GARM/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("H4");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, {});
    auto& boss = opponents.bosses();
    REQUIRE(boss.present());
    boss.wake();
    EnemyHit hit;
    hit.damage = 1000000;
    boss.hurt(hit);
    REQUIRE_FALSE(boss.view().alive);

    s32 frame = 0;
    s32 victoryFrame = -1;
    s32 victories = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.spew = [](const CombatSpew&) {};
    events.fallen = [&](const Vec3&) {
        victoryFrame = frame;
        ++victories;
    };
    std::array<s32, 2> starts{-1, -1};
    std::array<u32, 2> ids{};
    std::array<f32, 2> previousFrames{};
    constexpr std::array kNames{"GAR1DEATH1", "GAR1DEATH2"};
    s32 deathRan = -1;
    for (frame = 0; frame < 600; ++frame) {
        opponents.update(2, 1.0f / 30, {}, {}, host, host, host);
        if (boss.present() && !boss.fighter().animation().finished()) {
            deathRan = frame;
        }
        effects.update(1.0f / 30);
        for (usize i = 0; i < effects.count(); ++i) {
            const auto& effect = effects.effect(i);
            for (usize part = 0; part < kNames.size(); ++part) {
                if (effect.name != kNames[part]) {
                    continue;
                }
                if (starts[part] < 0) {
                    starts[part] = frame;
                    ids[part] = effect.id;
                }
                REQUIRE(effect.id == ids[part]);
                REQUIRE_FALSE(effect.repeats);
                // A wrap is visible even if no new effect instance was created.
                REQUIRE(effect.player.frame() >= previousFrames[part]);
                previousFrames[part] = effect.player.frame();
                CHECK(effect.player.secondsPerFrame() == Catch::Approx(1.0f / 30));
                if (part == 0 && frame >= 250) {
                    REQUIRE(effect.player.finished());
                    CHECK(effect.player.frame() == 240);
                    CHECK(effect.secondsLeft > 279);
                }
            }
        }
    }
    // GARM.DEATH uses a 120/900-second frame period: cues at frames 1 and 30,
    // then the 90-frame sequence and two-second hold before BossDeath. The hold counts from the
    // frame the sequence last ran, and sixty updates of 1/30 s fall just short of two seconds.
    CHECK(starts[0] >= 0);
    CHECK(starts[0] <= 4);
    CHECK(starts[1] - starts[0] == Catch::Approx(116).margin(1));
    CHECK(victories == 1);
    CHECK(deathRan == 356);
    CHECK(victoryFrame - deathRan == 61);
    CHECK_FALSE(boss.present());
    CHECK(effects.playing(ids[0]));
    CHECK_FALSE(effects.playing(ids[1]));
    CHECK(previousFrames[1] == 403);
    opponents.close();
    CHECK_FALSE(effects.playing(ids[0]));
}

TEST_CASE("Chimera arena binds and updates head health meters through the opponent phase",
          "[game][screens][level-opponents][chimera][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("CRITTER/CHIMERA.WAD");
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    test::assetOrSkip("ITEMS/LEVELA5/objects.ngc");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("A5");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, {});
    REQUIRE(opponents.meter().count() == 3);
    REQUIRE(opponents.meter().showing());
    const auto before = opponents.bosses().healthMeters();
    REQUIRE(before.size() == 3);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    EnemyHit hit;
    hit.damage = 62;
    opponents.bosses().wake();
    opponents.bosses().hurt(hit, 2);
    opponents.update(2, 1.0f / 30.0f, {}, {}, host, host, host);
    CHECK(opponents.meter().meter(0).shown() == before[0].health);
    CHECK(opponents.meter().meter(1).shown() == before[1].health - 6);
    CHECK(opponents.meter().meter(2).shown() == before[2].health);
    opponents.close();
    REQUIRE_FALSE(opponents.meter().bound());
}

TEST_CASE("a blast reaches a generator once, unless its blow is slight enough to come again",
          "[level-opponents][generators][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("ITEMS/LEVELE/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("E1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.generators().count() > 0);
    const s32 generator = firstStandingGenerator(opponents.generators());
    REQUIRE(generator >= 0);
    const Vec3 at = opponents.generators().positionOf(generator);
    const f32 full = opponents.generators().healthOf(generator);
    std::vector<s32> reached;
    opponents.blast(at, 1.0f, 2.0f, reached, players);
    const f32 once = opponents.generators().healthOf(generator);
    CHECK(once < full);
    CHECK(reached.empty()); // two or less may come again
    opponents.blast(at, 1.0f, 2.0f, reached, players);
    CHECK(opponents.generators().healthOf(generator) < once);
    const f32 twice = opponents.generators().healthOf(generator);
    opponents.blast(at, 1.0f, 3.0f, reached, players);
    CHECK(reached == std::vector<s32>{1000 + generator});
    const f32 thrice = opponents.generators().healthOf(generator);
    CHECK(thrice < twice);
    opponents.blast(at, 1.0f, 3.0f, reached, players);
    CHECK(opponents.generators().healthOf(generator) == thrice);
    opponents.close();
}

TEST_CASE("area blasts and Thunder Hammer give gargoyles distance-independent horizontal recoil",
          "[level-opponents][gargoyle][critter-knockback][items][assets]") {
    const bool hammer = GENERATE(false, true);
    const f32 distance = GENERATE(0.0f, 2.0f, 8.0f);
    CAPTURE(hammer, distance);
    const auto root = test::assetOrSkip("CRITTER/GAR_EAGL.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    const ClassDataSet classes;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    AmbientDimmer dimmer;
    PlayerArsenal arsenal;
    LevelFixtures fixtures;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    EnemyScales scales;
    scales.health = 100;
    auto& critters = opponents.critters();
    critters.open(device, root, nullptr, scales, 'B');
    const Vec3 placed{distance, 3, 0};
    const auto id = critters.spawnGargoyle(placed, 0, "GAR_EAGL");
    REQUIRE(id);
    critters.hold(*id, true);
    for (s32 frame = 0; frame < 120; ++frame) {
        critters.update(2, 1.0f / 30, {});
    }
    REQUIRE(critters.moveOf(*id) == "READY");
    REQUIRE(critters.positionOf(*id) == placed);
    const auto bodies = critters.targets();
    REQUIRE_FALSE(bodies.empty());
    // The item query visits animated collision nodes; an area blast's roster
    // query uses the root. Both supply a planar unit vector, but the node can
    // lie away from the body's floor anchor even when their XZ roots coincide.
    const Vec3 radial = hammer ? bodies.front().base : placed;
    const f32 health = critters.healthOf(*id);
    PlayerAttacks attacks;
    if (hammer) {
        test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
        REQUIRE(weapons.load(root / "WEAPONS"));
        arsenal.bind({device, classes, weapons, world.collision(), effects, audio, nullptr, {}});
        attacks.bind({device, classes, world, weapons, effects, audio, nullptr, arsenal, dimmer});
        auto& player = players[0];
        player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        player.actor.save().progress().inventory.addPowerup(powerup::kWeapon, damage::kHammer, 2,
                                                            -1);
        player.figure->animate(0, 2, 1.0f / 30, PlayerDeed::Hammer);
        for (s32 frame = 0;
             frame < 180 && player.figure->animator().itemReleased() == PlayerDeed::None; ++frame) {
            player.figure->animate(0, 2, 1.0f / 30);
        }
        REQUIRE(player.figure->animator().itemReleased() == PlayerDeed::Hammer);
        attacks.useItemAttack(0, players);
        test::ScriptedFixtures fixtureHost;
        test::ScriptedAttacks attackHost;
        const PlayerAttacks::Targets targets{opponents, fixtures, fixtureHost, attackHost};
        for (s32 frame = 0; frame < 180 && critters.healthOf(*id) == health; ++frame) {
            attacks.updateProjectiles(1.0f / 60, players, targets);
        }
    } else {
        std::vector<s32> reached;
        opponents.blast(Vec3{0}, 20, 10, reached, players, EnemyHit::kKnockDown);
    }
    REQUIRE(critters.healthOf(*id) < health);
    REQUIRE(critters.alive(*id));
    critters.update(2, 1.0f / 30, {});
    // CritterExpCollide normalizes XZ and clears Y before CritterDamage.
    // A 0x20 blow contributes 7.5 units/second, irrespective of area radius.
    const f32 recoil = glm::length(Vec2{radial.x, radial.z}) > 0 ? 7.5f / 30 : 0;
    const Vec3 moved = critters.positionOf(*id) - placed;
    CHECK(glm::length(Vec2{moved.x, moved.z}) == Catch::Approx(recoil).margin(1e-5f));
    CHECK(critters.positionOf(*id).y == Catch::Approx(placed.y));
    CHECK(glm::dot(Vec2{moved.x, moved.z}, Vec2{radial.x, radial.z}) >= 0);
    attacks.clear();
    opponents.close();
}

TEST_CASE("Temple generator damage plays realm particles and each accepted hit sounds",
          "[level-opponents][generators][enemy-feedback][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("ITEMS/LEVELE/ANIM.PS2");
    test::assetOrSkip("AUDIO/CATH.VBK");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("E1")));
    ItemArchive weapons;
    EffectTrees effects;
    AudioMixer mixer(48000);
    SoundPlayer sound(mixer);
    LevelSoundscape audio;
    audio.open(root, &sound, world.audio(), 'E');
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.generators().count() > 0);
    const s32 generator = firstStandingGenerator(opponents.generators());
    REQUIRE(generator >= 0);
    REQUIRE(opponents.generators().kindOf(generator) == -2);
    const f32 health = opponents.generators().healthOf(generator);
    opponents.strikeGenerator(generator, 1, 0);
    CHECK(opponents.generators().healthOf(generator) < health);
    CHECK(effects.count() == 0); // audio on damage, debris only when the state crumbles
    CHECK(sound.voiceCount() == 1);
    opponents.strikeGenerator(generator, health * 0.5f, 0);
    REQUIRE(effects.count() == 1);
    CHECK(effects.effect(0).name == "GENHIT");
    CHECK(effects.effect(0).archive == &world.items());
    CHECK(effects.effect(0).particles.field().size() == 3);
    CHECK(sound.voiceCount() == 2);
    effects.update(0.2f);
    const auto& effect = effects.effect(0);
    CHECK(effect.particles.field().particleCount() > 0);
    for (usize i = 0; i < effect.particles.field().size(); ++i) {
        CHECK(effect.particles.field().textureOf(i) != &device.whiteTexture());
        CHECK(effect.particles.field().emitter(i).node() ==
              effect.transform() * effect.pose.matrices()[i + 2]);
    }
    opponents.strikeGenerator(generator, health, 0);
    REQUIRE(effects.count() == 2);
    CHECK(effects.effect(1).name == "GENDIE");
    CHECK(effects.effect(1).particles.field().size() == 4);
    CHECK(sound.voiceCount() == 3);
    opponents.strikeGenerator(generator, health, 0);
    CHECK(sound.voiceCount() == 3);

    // Follow the real hit -> feedback -> bank -> mixer path, not just the name builder.
    auto& enemies = opponents.enemies();
    REQUIRE(enemies.loadKind(13));
    const auto enemy = enemies.spawn(EnemySpawn{.kind = 13, .tier = 2, .placed = true}, {});
    REQUIRE(enemy);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.award = [](s32, s32, bool) {};
    events.levels = [] {};
    EnemyHit hit;
    hit.damage = 1;
    enemies.hurt(*enemy, hit);
    opponents.settleRewards(players, host, host);
    CHECK(sound.voiceCount() == 4);
    hit.damage = 100000;
    enemies.hurt(*enemy, hit);
    opponents.settleRewards(players, host, host);
    CHECK(sound.voiceCount() == 5);
    opponents.settleRewards(players, host, host);
    CHECK(sound.voiceCount() == 5);
    std::array<f32, 8192> samples{};
    mixer.mix(samples);
    CHECK(std::ranges::any_of(samples, [](f32 value) { return value != 0; }));
    opponents.close();
    CHECK(effects.count() == 0);
    audio.close();
}

TEST_CASE("a damaged gargoyle's authored roar reaches the battlefield sound bank and mixer",
          "[level-opponents][gargoyle-roar][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GAR_EAGL.WAD").parent_path().parent_path();
    test::assetOrSkip("audio/BATTLE.vbk");
    const auto stage = test::sampleLevel("gargoyle-roar-audio");
    test::FakeRenderDevice device;
    LevelWorld world;
    LevelRef level;
    level.name = "test";
    level.items = "missing";
    REQUIRE(world.load(device, stage, level));
    ItemArchive weapons;
    EffectTrees effects;
    AudioMixer mixer(48000);
    SoundPlayer sound(mixer);
    LevelSoundscape audio;
    LevelAudioInfo bank;
    bank.bank = "BATTLE";
    audio.open(root, &sound, &bank, 'H');
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 20}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& critters = opponents.critters();
    critters.open(device, root, nullptr, {}, 'H');
    const auto id = critters.spawnGargoyle(Vec3{0}, 0, "GAR_EAGL");
    REQUIRE(id);
    critters.hold(*id, true);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    for (s32 frame = 0; frame < 120; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE(sound.voiceCount() == 0);
    EnemyHit hit;
    hit.player = 0;
    hit.damage = 100;
    critters.hurt(*id, hit);
    // Discard the immediate impact cue so only the move's roar reaches this mixer.
    const auto impact = critters.takeCues();
    REQUIRE(impact.size() == 1);
    REQUIRE(impact.front().sound == "S_GRGHHIT");
    for (s32 frame = 0; frame < 90; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    CHECK(sound.voiceCount() == 1);
    std::array<f32, 8192> samples{};
    mixer.mix(samples);
    CHECK(std::ranges::any_of(samples, [](f32 value) { return value != 0; }));
    opponents.close();
    audio.close();
}

TEST_CASE("boss arenas propagate elemental scaling to summoned swarm enemies",
          "[level-opponents][damage][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G5");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level()->bossType >= 0);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& enemies = opponents.enemies();
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn(EnemySpawn{.kind = kGruntKind, .tier = 3, .placed = true}, {});
    REQUIRE(id);
    const f32 before = enemies.healthOf(*id);
    EnemyHit hit;
    hit.damage = 20;
    hit.flags = 1;
    enemies.hurt(*id, hit);
    CHECK(enemies.healthOf(*id) ==
          Catch::Approx(before - (20 - enemyKind(kGruntKind).armor) * 1.25f));
    opponents.close();
    effects.clear();
}

TEST_CASE("standing generators block player movement and release it when destroyed",
          "[level-opponents][generator-collision]") {
    const auto root = test::scratchDirectory("player-generator-collision");
    writeMeleeEnemy(root, kGruntKind);
    writeTextFile(root / "MONSTERS/GRU/objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
      {"index":1,"name":"GEN_GRU1L1","file":"body.obj","meshTriangles":1}]})");
    test::convertModelFixture(root / "MONSTERS/GRU");
    writeTextFile(root / "world.json", R"({"objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,
        "xSize":3,"zSize":1,"hitPoints":10}],
      "itemInstances":[{"info":0,"position":[0,0,0],"rotation":[0,0.7,0],
        "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    WorldLayout layout;
    REQUIRE(layout.load(root));
    opponents.enemies().open(device, root, nullptr, 4, {}, 1);
    REQUIRE(opponents.generators().bind(device, layout, opponents.enemies(), nullptr, {}, 1));
    REQUIRE(opponents.generators().count() == 1);
    const Obstacle box = opponents.generators().boxOf(0);
    PlayerActor player;
    const Vec3 from{0, 0, -12};
    const Vec3 to{0, 0, 12};
    player.spawn(0, {}, nullptr, from, 0);
    // The box holds the body its whole width off, as the level's other items do.
    Vec3 stopped = from;
    for (s32 step = 0; step < 40; ++step) {
        stopped = opponents.resolveMovement(player, stopped, stopped + Vec3{0, 0, 0.25f}).to;
        CHECK(glm::distance(box.pushOut(stopped, player.reach()), stopped) < 1e-4f);
    }
    CHECK(box.touchedBy(stopped, player.reach(), 1e-3f));
    const Vec3 swept = opponents.resolveMovement(player, from, to).to;
    CHECK(glm::distance(swept, to) > player.radius()); // The rotated box deflects the step.
    CHECK(glm::distance(box.pushOut(swept, player.reach()), swept) < 1e-4f);
    // The step a member in the way is shoved by meets the generators by the same width.
    const Vec3 itemEnd = opponents.itemStep(player, from, to);
    CHECK(itemEnd == swept);
    CHECK(glm::distance(itemEnd,
                        BodyCollision::resolveItems(from, to, player.radius(), player.height(),
                                                    opponents.generators().obstacles())) > 1e-3f);
    const Vec3 above{0, box.height + 1, -12};
    CHECK(opponents.resolveMovement(player, above, above + Vec3{0, 0, 24}).to ==
          above + Vec3{0, 0, 24});
    opponents.generators().strike(0, 1000000, 0);
    REQUIRE_FALSE(opponents.generators().standing(0));
    CHECK(opponents.resolveMovement(player, from, to).to == to);
    CHECK(opponents.itemStep(player, from, to) == to);
    opponents.close();
}

TEST_CASE("the opponent movement recheck preserves player wall clearance",
          "[level-opponents][collision][tower-wings][g4-stair-recheck]") {
    const auto stage = test::sampleLevel("player-wall-clearance");
    writeTextFile(stage / "world.json", R"({"objects":[
      {"name":"GROUND","position":[0,0,0],"flags":4},
      {"name":"LOWERED_GATE","position":[0,0,0],"flags":2},
      {"name":"WALL","position":[0,0,0],"flags":2}]})");
    writeTextFile(stage / "collision.json", R"({"objects":[
      {"object":0,"normals":[0,1,0,0,1,0],
       "vertices":[-10,0,-10,10,0,-10,10,0,10,-10,0,-10,10,0,10,-10,0,10]},
      {"object":1,"normals":[-1,0,0,-1,0,0],
       "vertices":[0,-8,-5,0,1.8,-5,0,1.8,5,0,-8,-5,0,1.8,5,0,-8,5]},
      {"object":2,"normals":[-1,0,0,-1,0,0],
       "vertices":[4,0,-5,4,5,-5,4,5,5,4,0,-5,4,5,5,4,0,5]}]})");
    test::FakeRenderDevice device;
    LevelWorld world;
    LevelRef level;
    level.name = "test";
    level.items = "missing";
    REQUIRE(world.load(device, stage, level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    PlayerActor& actor = players[0].actor;
    actor.spawn(0, {}, nullptr, {-2, 0, 0}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, stage, 1}, players);
    // The lowered gate intersects the cylinder's low probe, but is wholly below
    // the native wall volume (Y=2 for this body). A post-body recheck must retain
    // that face filter as well as the walking query's foot/head clearance.
    for (s32 step = 0; step < 80; ++step) {
        const Vec3 before = actor.position();
        actor.slide({0.05f, 0, 0}, &world.collision());
        const Vec3 walked = actor.position();
        const Vec3 rechecked = opponents.resolveMovement(actor, before, walked).to;
        REQUIRE(glm::distance(walked, rechecked) < 1e-4f);
        actor.place(rechecked);
    }
    CHECK(actor.position().x == Catch::Approx(2.0f).margin(0.001f));
    // This is not a bypass of the second wall check: an opponent could push
    // a body into a full-height wall, and that position must still be corrected, to a
    // width from the wall as PlayerWallCollide's sphere stands.
    const Vec3 blocked = opponents.resolveMovement(actor, actor.position(), {3.8f, 0, 0}).to;
    CHECK(blocked.x == Catch::Approx(4.0f - actor.reach()));
    opponents.close();
}

TEST_CASE("mountain creatures stop players until their dying collision bodies are removed",
          "[level-opponents][collision][assets]") {
    const auto root = test::assetOrSkip("CRITTER/GOLEM.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GOLEM/LEVELB/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GAR_EAGL/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    for (const auto kind : {CombatantKind::Golem, CombatantKind::Gargoyle}) {
        opponents.critters().open(device, root, nullptr, {}, 'B');
        const auto id = opponents.critters().spawn(kind, Vec3{0}, 0.8f);
        REQUIRE(id);
        const auto bodies = opponents.critters().targets(true);
        REQUIRE_FALSE(bodies.empty());
        const Vec3 centre = bodies.back().base + Vec3{0, bodies.back().height * 0.5f, 0};
        const Vec3 from{centre.x, 0, centre.z - 30};
        const Vec3 to{centre.x, 0, centre.z + 30};
        PlayerActor player;
        player.spawn(0, {}, nullptr, from, 0);
        Vec3 stop = from;
        bool contacted = false;
        for (s32 step = 0; step < 240 && !contacted; ++step) {
            const Vec3 wanted = stop + Vec3{0, 0, 0.25f};
            stop = opponents.resolveMovement(player, stop, wanted).to;
            contacted = glm::distance(stop, wanted) > 1e-4f;
        }
        CAPTURE(static_cast<s32>(kind), stop.x, stop.y, stop.z);
        REQUIRE(contacted);
        const auto target = TargetAssist::around(
            stop, player.height(), opponents.critters().targets(), player.radius() + 1);
        REQUIRE(target);
        CHECK(target->id == *id);
        EnemyHit hit;
        hit.damage = 1000000;
        opponents.critters().hurt(*id, hit);
        REQUIRE_FALSE(opponents.critters().alive(*id));
        // PlayerCollideEnemies uses CritterMoveNodeCol(..., -1, 2), just
        // like swarm movement: hp == 0 is not CritterDelInst. Damage targets
        // disappear immediately, but a golem's remaining body stays solid.
        CHECK(opponents.critters().targets().empty());
        CHECK_FALSE(opponents.critters().targets(true).empty());
        if (kind == CombatantKind::Golem) {
            CHECK(glm::distance(opponents.resolveMovement(player, from, to).to, to) > 1);
        }
        for (s32 frame = 0; frame < 600 && opponents.critters().count() > 0; ++frame) {
            opponents.critters().update(2, 1.0f / 30, {});
        }
        REQUIRE(opponents.critters().count() == 0);
        CHECK(opponents.critters().targets(true).empty());
        CHECK(glm::distance(opponents.resolveMovement(player, from, to).to, to) < 1e-4f);
        opponents.close();
    }
}

/** A golem of its own making whose one solid part, BODY, is two wide about (0, `partY`, 3) and
 * whose body is half a unit wide and four high either side of (0, 4, 0); its root. */
std::filesystem::path writeContactGolem(f32 partY) {
    const auto root = test::scratchDirectory("level-opponents-contact-golem");
    const auto archive = root / "MONSTERS/GOLEM/LEVELG";
    std::filesystem::create_directories(root / "critter");
    std::filesystem::create_directories(archive / "models");
    std::filesystem::create_directories(archive / "textures");
    writeTextFile(archive / "models/body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"models/body.obj","meshTriangles":1}]})");
    writeFile(archive / "textures/skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
      {"index":0,"name":"SKIN","file":"textures/skin.png","width":2,"height":2,"flags":0}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"BODY",
      "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
      "sequences":[{"name":"STEP","frames":3}]}]})");
    writeTextFile(root / "critter/GOLEM.json",
                  std::format(R"({{
      "descriptors":[{{"prefix":"BODY","name":"GOLEM","type":{}}}],
      "types":[{{"moveCount":2,"maxHealth":100,"radius":4,"wallRadius":0.5,
                 "originOffset":[0,4,0],"typeFlags":258,"colCount":1}}],
      "nodes":[{{"nodeName":"BODY","position":[0,{},3],"radius":2,"flags":8}}],
      "moves":[{{"name":"READY","anim":"STEP","type":32,"interrupt":60}},
        {{"name":"DEATH","anim":"STEP","type":17,"priority":999}}]}})",
                              static_cast<s32>(CombatantKind::Golem), partY));
    return root;
}

TEST_CASE("a great one's solid part holds a player's collision centre a whole width off",
          "[level-opponents][collision][critter-contact]") {
    // CritterMoveNodeCol (0x800374FC) meets a solid part col_radius, the class's whole width,
    // beyond its own radius, across and up or down from the player's collision centre; a part
    // out of that band leaves the player to the body behind it. The step is put out toward a
    // point about the great one's c.pos, its body half a unit wide cut to none (pmotion.c
    // 4195-4219), which lies within either; so the step that would end within reach of the part
    // or the body keeps none of its way in.
    f32 partY = 4;
    f32 stopZ = 6.75f;
    SECTION("the part's band holds the collision centre") {}
    SECTION("a part held over the band leaves the player to the body") {
        partY = 6.25f;
        stopZ = 2.25f;
    }
    SECTION("a part held under the band leaves the player to the body") {
        partY = -1.25f;
        stopZ = 2.25f;
    }
    const auto root = writeContactGolem(partY);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.critters().open(device, root, nullptr, {}, 'G');
    REQUIRE(opponents.critters().spawnGolem(Vec3{0}, 0));
    REQUIRE(opponents.critters().targets(true).size() == 2);
    PlayerActor player;
    player.spawn(0, {}, nullptr, {0, 0, 20}, 0);
    REQUIRE(player.reach() == 1.5f);
    REQUIRE(player.followPoint().y - player.position().y == 2.5f);
    Vec3 stop = player.position();
    for (s32 step = 0; step < 120; ++step) {
        stop = opponents.resolveMovement(player, stop, stop + Vec3{0, 0, -0.25f}).to;
    }
    CHECK(stop.x == 0);
    CHECK(stop.y == 0);
    CHECK(stop.z == Catch::Approx(stopZ).margin(1e-3));
    opponents.close();
}

TEST_CASE("a great one a step meets lies from the step's end by the original's fast length",
          "[level-opponents][collision][critter-contact]") {
    // PlayerCollideItems measures the great one CritterMoveNodeCol answers by fqdist from where
    // the step ends (0x80087C44), as it measures the swarm's pick, so the two compare alike; a
    // step slanting 0.76 off an axis reads over two per cent long.
    const auto root = writeContactGolem(4);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.critters().open(device, root, nullptr, {}, 'G');
    REQUIRE(opponents.critters().spawnGolem(Vec3{0}, 0));
    // Through the middle of its solid part, about (0, 4, 3).
    const Vec3 from{-1, 0, 3 - 0.76f};
    const Vec3 to{1.5f, 0, 3 + 1.14f};
    PlayerActor player;
    player.spawn(0, {}, nullptr, from, 0);
    const ItemContact met = opponents.collideItems(player, from, to, player.reach());
    REQUIRE(met.critter);
    CHECK_FALSE(met.enemy);
    CHECK(met.count == 1);
    const Vec3 back = met.contact - to;
    CHECK(met.endpointDistance == approximateFlatLength(back));
    CHECK(met.endpointDistance > 1.02f * std::hypot(back.x, back.z));
    opponents.close();
}

TEST_CASE("a player's step passes a great one that CritterMoveNodeCol's prefilters leave out",
          "[level-opponents][collision][critter-contact]") {
    // PlayerCollideItems meets the great ones through CritterMoveNodeCol (pmotion.c 4172), which
    // leaves out a solid part (CritterExpNodeColSub, 0x8003794C-0x80037998) or a body
    // (0x80037654-0x800376B0) farther from where the step ends along the ground than its reach,
    // with the step's squared length to spare, or above that end by more than its reach and the
    // step's squared rise, before its cylinder test. The golem's part is two wide, so a player
    // 1.5 wide meets it 3.5 out across and up or down from its collision centre, 2.5 over its
    // feet; its body is far off.
    f32 partY = 5.9f;
    Vec3 from{3, 0, 3};
    Vec3 to{2.8f, -0.5f, 3};
    bool met = false;
    SECTION("a step dropping past a part above it is left out by its rise") {
        // It starts 3 across and 3.4 under the part, leaning toward it, which the cylinder meets;
        // it ends 3.9 under it, past 3.5 + 0.25.
    }
    SECTION("the same met on a level step") {
        to.y = 0;
        met = true;
    }
    SECTION("a step out of an overlap at the side is left out along the ground") {
        // It starts 3.499 out by the fast length and leans away by under a hundredth, which the
        // cylinder still meets; its end lies 12.509 squared along the ground from the part, past
        // 12.25 + 0.25.
        partY = 2.5f;
        from = {0.02625f, 0, 3 + 3.497375f};
        to = from + Vec3{0.5f, 0, 0};
    }
    SECTION("the same overlap met on a short step") {
        // Its end lies 12.248 squared from the part, within 12.25 + 0.01.
        partY = 2.5f;
        from = {0.02625f, 0, 3 + 3.497375f};
        to = from + Vec3{0.1f, 0, 0};
        met = true;
    }
    const auto root = writeContactGolem(partY);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.critters().open(device, root, nullptr, {}, 'G');
    REQUIRE(opponents.critters().spawnGolem(Vec3{0}, 0));
    PlayerActor player;
    player.spawn(0, {}, nullptr, from, 0);
    REQUIRE(player.reach() == 1.5f);
    // The cylinder alone meets every one of these steps.
    const Vec3 lift{0, 2.5f, 0};
    REQUIRE(movementTouchesBody(from + lift, to + lift, {0, partY, 3}, 3.5f, 3.5f));
    const ItemContact contact = opponents.collideItems(player, from, to, player.reach());
    CHECK(contact.critter.has_value() == met);
    CHECK_FALSE(contact.enemy);
    opponents.close();
}

TEST_CASE(
    "the Auto Attack stop holds a player off a great one's part by the original's fast length",
    "[level-opponents][collision][critter-contact][auto-attack-stop]") {
    // Under Auto Attack the pick holds the step where it began (pmotion.c 1412-1414), and
    // LineCylinderCollide measures the way across by fqdist (combat.c 549-555): at a slant of
    // atan(0.76) a player 1.5 wide meets the golem's part, two wide, only 3.419 out from its
    // middle, not 3.5. Quarter steps in from 9.45 out take the one ending 3.45 out and are held
    // there, where the true circle held them a step further out.
    const auto root = writeContactGolem(2.5f);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.critters().open(device, root, nullptr, {}, 'G');
    REQUIRE(opponents.critters().spawnGolem(Vec3{0}, 0));
    const Vec3 part{0, 0, 3};
    const Vec3 out = glm::normalize(Vec3{0.76f, 0, 1});
    const Vec3 step = -0.25f * out;
    Vec3 at = part + 9.45f * out;
    PlayerActor player;
    player.spawn(0, {}, nullptr, at, 0);
    REQUIRE(player.reach() == 1.5f);
    constexpr s32 kMostSteps = 64;
    s32 taken = 0;
    for (; taken < kMostSteps; ++taken) {
        const Vec3 held = opponents.resolveMovement(player, at, at + step, {.autoAttack = true}).to;
        if (glm::distance(held, at + step) > 1e-4f) {
            CHECK(held == at);
            break;
        }
        at = held;
    }
    const Vec3 across = at - part;
    CAPTURE(taken, at.x, at.z);
    CHECK(taken == 24);
    CHECK(glm::length(Vec2{across.x, across.z}) == Catch::Approx(3.45f).margin(1e-4f));
    CHECK(approximateFlatLength(across) > 3.5f);
    CHECK(approximateFlatLength(across + step) <= 3.5f);
    opponents.close();
}

TEST_CASE("Auto Attack stops a player's step at the swarm and the great ones, a charge only at the "
          "great ones, and never at a generator",
          "[level-opponents][collision][auto-attack-stop]") {
    // PlayerCollideItems meets one of the swarm whose middle a step ends within col_radius and its
    // own radius of, or a great one's solid part or body, and Auto Attack then zeroes the step but
    // for its rise (pmotion.c 4101-4234, 0x80082820-0x8008283C). Generators are another sweep's.
    const auto root = writeContactGolem(4);
    writeMeleeEnemy(root, kGruntKind);
    writeTextFile(root / "MONSTERS/GRU/objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
      {"index":1,"name":"GEN_GRU1L1","file":"body.obj","meshTriangles":1}]})");
    test::convertModelFixture(root / "MONSTERS/GRU");
    writeTextFile(root / "world.json", R"({"objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,
        "xSize":3,"zSize":1,"hitPoints":10}],
      "itemInstances":[{"info":0,"position":[10,0,0],"rotation":[0,0.7,0],
        "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    WorldLayout layout;
    REQUIRE(layout.load(root));
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 4, {}, 1);
    REQUIRE(opponents.generators().bind(device, layout, enemies, nullptr, {}, 1));
    REQUIRE(opponents.generators().count() == 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto grunt = enemies.spawn(
        EnemySpawn{.kind = kGruntKind, .position = {0, 0, 0}, .placed = true, .asleep = true}, {});
    REQUIRE(grunt);
    // The golem's one solid part stands four across and up or down about (-20, 4, 3).
    opponents.critters().open(device, root, nullptr, {}, 'G');
    REQUIRE(opponents.critters().spawnGolem(Vec3{-20, 0, 0}, 0));
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    REQUIRE(player.reach() + enemies.radiusOf(*grunt) == 3);
    constexpr CreatureContact kAuto{.autoAttack = true};
    constexpr CreatureContact kCharge{.autoAttack = true, .charging = true};
    // Where 64 quarter-unit steps from `start` along `way` end, how near the grunt they came and
    // whether every one kept to the line it began on.
    struct Walk {
        Vec3 at;
        f32 nearest;
        bool straight;
    };
    const auto walk = [&](const Vec3& start, const Vec3& way, CreatureContact contact) {
        Walk walked{start, glm::length(Vec2{start.x, start.z}), true};
        for (s32 step = 0; step < 64; ++step) {
            walked.at = opponents.resolveMovement(player, walked.at, walked.at + way, contact).to;
            walked.straight = walked.straight && walked.at.x == start.x && walked.at.y == start.y;
            walked.nearest = std::min(walked.nearest, glm::length(Vec2{walked.at.x, walked.at.z}));
        }
        return walked;
    };
    const Vec3 north{0, 0, 0.25f};
    const Vec3 south{0, 0, -0.25f};
    // Without Auto Attack the step is trimmed toward the point the grunt puts it out to, 2.5 off
    // its middle, inside that reach; so the first step to end within the reach keeps none of its
    // way in either, nor does any after it while nothing pushes it on.
    const Walk trimmed = walk({0.6f, 0, -6}, north, {});
    CHECK(trimmed.at == Vec3{0.6f, 0, -3});
    CHECK(trimmed.straight);
    // With it, the step from 3.06 off the grunt's middle that would end 2.81 off is the first
    // stopped, and so is every one after it; one ending 3.31 off goes on, as does a clear one.
    CHECK(walk({0.6f, 0, -6}, north, kAuto).at == Vec3{0.6f, 0, -3});
    CHECK(opponents.resolveMovement(player, {0.6f, 0, -3.5f}, {0.6f, 0, -3.25f}, kAuto).to ==
          Vec3{0.6f, 0, -3.25f});
    CHECK(opponents.resolveMovement(player, {5, 0, -6}, {5, 0, -5.75f}, kAuto).to ==
          Vec3{5, 0, -5.75f});
    // A stopped step keeps its rise, and leaves nothing to push, where the trim would leave the
    // way on to the point the grunt puts it out to (pmotion.c 1412-1414 before 1415-1417).
    const Vec3 near{0.6f, 0, -3};
    const Vec3 rising{0.6f, 0.5f, -2.75f};
    const CreatureStep stopped = opponents.resolveMovement(player, near, rising, kAuto);
    CHECK(stopped.to == Vec3{0.6f, 0.5f, -3});
    CHECK(stopped.away == Vec3{0});
    CHECK(opponents.resolveMovement(player, near, rising).away != Vec3{0});
    // A charge is not stopped by the grunt, with Auto Attack or without: a step it ends inside the
    // grunt's reach runs on into it at three quarters of its pace (0x80082724-0x80082760,
    // 0x80347C00). So it ploughs straight through, coming within its width of the grunt's middle:
    // twelve whole strides to its reach, seventeen of three quarters on until a step heads away
    // from the middle (the one leaving level with it still heads in), then whole strides again.
    for (const CreatureContact contact : {kCharge, CreatureContact{.charging = true}}) {
        CAPTURE(contact.autoAttack);
        CHECK(opponents.resolveMovement(player, {0.6f, 0, -3}, {0.6f, 0, -2.75f}, contact).to ==
              Vec3{0.6f, 0, -2.8125f});
        const Walk charged = walk({0.6f, 0, -6}, north, contact);
        CHECK(charged.straight);
        CHECK(charged.nearest == Catch::Approx(0.6f));
        constexpr s32 kSlowed = 17;
        CHECK(charged.at.z == Catch::Approx(-6.0f + static_cast<f32>(64 - kSlowed) * north.z +
                                            static_cast<f32>(kSlowed) * 0.75f * north.z));
    }
    // The golem's part stops a step that would touch it, a charge's too. Without Auto Attack the
    // point it is put out to lies about the golem's c.pos, within the part, so it holds there too.
    for (const CreatureContact contact : {kAuto, kCharge, CreatureContact{}}) {
        CAPTURE(contact.autoAttack, contact.charging);
        const Vec3 stop = walk({-20, 0, 10.1f}, south, contact).at;
        CHECK(stop.x == -20);
        CHECK(stop.y == 0);
        CHECK(stop.z == Catch::Approx(6.6f).margin(1e-4));
    }
    // A generator pushes a step out the same way whatever its contact.
    const Vec3 from{10, 0, -12};
    const Vec3 to{10, 0, 12};
    const Vec3 pushed = opponents.resolveMovement(player, from, to).to;
    CHECK(glm::distance(pushed, to) > player.radius());
    CHECK(opponents.resolveMovement(player, from, to, kAuto).to == pushed);
    CHECK(opponents.resolveMovement(player, from, to, kCharge).to == pushed);
    // A grunt killed stops nothing.
    EnemyHit hit;
    hit.damage = 1000000;
    enemies.hurt(*grunt, hit);
    REQUIRE_FALSE(enemies.alive(*grunt));
    CHECK(opponents.resolveMovement(player, {0.6f, 0, -3}, {0.6f, 0, -2.75f}, kAuto).to ==
          Vec3{0.6f, 0, -2.75f});
    opponents.close();
}

TEST_CASE("a charge that meets the swarm and a great one together answers whichever lies nearer "
          "where the step ends",
          "[level-opponents][collision][auto-attack-stop][charge]") {
    // PlayerCollideItems picks the one of the swarm met nearest the step's end; the first great
    // one or boss met takes the pick only when strictly nearer (pmotion.c 4146-4153, 4179-4186).
    // A charge runs on into a swarm pick at three quarters of its pace, before Auto Attack is
    // asked (0x80082724-0x80082760); a great one's pick stops it under Auto Attack, and otherwise
    // the two met leave it no point to be put out to but where it began (pmotion.c 4222-4226).
    // The golem's solid part reaches 3.5 across about (0, 4, 3) from the player's collision
    // centre, the grunt's middle 3 across.
    struct Meeting {
        std::string_view name;
        Vec3 grunt;
        Vec3 from;
        Vec3 to;
        bool swarm;              ///< whether the grunt keeps the pick
        bool wall = false;       ///< a wall stands between the step and the grunt's middle
        f32 critterDistance = 0; ///< how far the golem's contact lies from the step's end
    };
    const auto meeting = GENERATE(
        // The step ends heading straight into the grunt and passes the golem's part beside it,
        // nearest half a unit back along the step.
        Meeting{"the grunt nearer", {3, 0, -0.25f}, {3, 0, 3.5f}, {3, 0, 2.5f}, true},
        // Both are met where the step ends: the golem is not strictly nearer.
        Meeting{"both at the end", {3, 0, 0.75f}, {3, 0, 4.5f}, {3, 0, 3.5f}, true},
        // The step ends heading straight into the golem's part and passes the grunt beside it.
        Meeting{"the golem nearer", {2.9f, 0, 6.9f}, {0, 0, 7.4f}, {0, 0, 6.4f}, false},
        // A wall keeps the grunt from the step, though it is still met; the golem further from
        // the step's end takes the pick.
        Meeting{
            "the grunt walled off", {3, 0, -0.25f}, {3, 0, 3.5f}, {3, 0, 2.5f}, false, true, 0.5f});
    CAPTURE(meeting.name);
    const auto root = writeContactGolem(4);
    writeMeleeEnemy(root, kGruntKind);
    WorldCollision collision;
    CollisionTriangle floor;
    floor.vertices = {Vec3{-50, 0, -50}, Vec3{50, 0, -50}, Vec3{0, 0, 50}};
    CollisionTriangle wall;
    wall.normal = {0, 0, 1};
    wall.vertices = {Vec3{-10, 0, 1.5f}, Vec3{10, 0, 1.5f}, Vec3{0, 20, 1.5f}};
    collision.build({floor, wall});
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    auto& enemies = opponents.enemies();
    enemies.open(device, root, meeting.wall ? &collision : nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto grunt = enemies.spawn(
        EnemySpawn{.kind = kGruntKind, .position = meeting.grunt, .placed = true, .asleep = true},
        {});
    REQUIRE(grunt);
    opponents.critters().open(device, root, nullptr, {}, 'G');
    REQUIRE(opponents.critters().spawnGolem(Vec3{0}, 0));
    PlayerActor player;
    player.spawn(0, {}, nullptr, meeting.from, 0);
    REQUIRE(player.reach() + enemies.radiusOf(*grunt) == 3);
    // Both are met, each counted once.
    const ItemContact met =
        opponents.collideItems(player, meeting.from, meeting.to, player.reach());
    CHECK(met.count == 2);
    constexpr CreatureContact kCharge{.autoAttack = true, .charging = true};
    constexpr CreatureContact kFreeCharge{.charging = true};
    if (meeting.swarm) {
        CHECK(met.enemy == grunt);
        CHECK_FALSE(met.critter);
        CHECK(met.endpointDistance == 0);
        const Vec3 slowed = meeting.from + 0.75f * (meeting.to - meeting.from);
        CHECK(opponents.resolveMovement(player, meeting.from, meeting.to, kCharge).to == slowed);
        CHECK(opponents.resolveMovement(player, meeting.from, meeting.to, kFreeCharge).to ==
              slowed);
    } else {
        CHECK_FALSE(met.enemy);
        REQUIRE(met.critter);
        CHECK(met.critter->node == 0);
        CHECK_FALSE(met.boss); // a great one's, by its pool slot
        CHECK(met.endpointDistance == Catch::Approx(meeting.critterDistance).margin(1e-4));
        CHECK(opponents.resolveMovement(player, meeting.from, meeting.to, kCharge).to ==
              meeting.from);
        const CreatureStep held =
            opponents.resolveMovement(player, meeting.from, meeting.to, kFreeCharge);
        CHECK(held.to == meeting.from);
        CHECK(held.away == Vec3{0});
    }
    opponents.close();
}

TEST_CASE("a step into Death meets him for every player, stopping dead under Auto Attack",
          "[level-opponents][death][auto-attack-stop]") {
    // PlayerCollideItems passes only IT of the swarm, so Death is met at col_radius and his
    // radius by every player, halo or not (pmotion.c 4126-4145): Auto Attack zeroes the step
    // there (0x80082820-0x8008283C), and otherwise it is trimmed toward the point he puts it out
    // to, 2.5 off his middle, inside that reach, so the step that meets him keeps none of its way
    // in either (pmotion.c 4195-4232).
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    auto& enemies = opponents.enemies();
    enemies.open(device, test::deathArchive(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto death = enemies.spawn({.kind = kDeathKind, .tier = 1, .placed = true}, {});
    REQUIRE(death);
    const Vec3 at = enemies.positionOf(*death);
    constexpr f32 kStep = 0.25f;
    constexpr CreatureContact kAuto{.autoAttack = true};
    for (const bool halo : {true, false}) {
        CAPTURE(halo);
        CharacterSave save;
        if (halo) {
            save.progress().inventory.addPowerup(powerup::kArmor, armor::kAntiDeath, 0, -1);
        }
        PlayerActor player;
        player.spawn(0, save, nullptr, at + Vec3{0, 0, -8}, 0);
        Vec3 trimmed = player.position();
        Vec3 stepped = trimmed;
        for (s32 step = 0; step < 48; ++step) {
            trimmed = opponents.resolveMovement(player, trimmed, trimmed + Vec3{0, 0, kStep}).to;
            stepped =
                opponents.resolveMovement(player, stepped, stepped + Vec3{0, 0, kStep}, kAuto).to;
        }
        CHECK(trimmed == stepped);
        // The first step that would end within the whole width is stopped, and every one after.
        const f32 held = player.reach() + enemies.radiusOf(*death);
        CAPTURE(stepped.z - at.z, held);
        CHECK(stepped.x == at.x);
        CHECK(at.z - stepped.z >= held);
        CHECK(at.z - stepped.z < held + kStep);
        // Stopped, nothing of the step is left to push; trimmed, the way on to the point he puts
        // it out to is.
        const Vec3 into = stepped + Vec3{0, 0, kStep};
        const CreatureStep stopped = opponents.resolveMovement(player, stepped, into, kAuto);
        CHECK(stopped.to == stepped);
        CHECK(stopped.away == Vec3{0});
        CHECK(opponents.resolveMovement(player, stepped, into).away != Vec3{0});
        // A step ending clear of him goes on.
        const Vec3 clear = at + Vec3{0, 0, -held - 2 * kStep};
        CHECK(opponents.resolveMovement(player, clear, clear + Vec3{0, 0, kStep}, kAuto).to ==
              clear + Vec3{0, 0, kStep});
    }
    opponents.close();
}

TEST_CASE("Auto Attack stops a player's step at a boss's body, and its charge too",
          "[level-opponents][collision][auto-attack-stop]") {
    // No boss part carries the solid flag, so CritterMoveNodeCol meets a boss by its body,
    // col_radius past its radius across and its half height up or down (critter.c 5826-5848).
    // The headed body stands three wide and eight high, its two heads two wide about it.
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.bosses().open(device, test::headedBodyAssets(), nullptr, {}, 'A');
    REQUIRE(opponents.bosses().spawn(boss_type::kChimera, Vec3{0}, 0));
    REQUIRE(opponents.bosses().targets(true).size() == 3);
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    REQUIRE(player.reach() == 1.5f);
    constexpr CreatureContact kAuto{.autoAttack = true};
    constexpr CreatureContact kCharge{.autoAttack = true, .charging = true};
    // Where quarter-unit steps north from ten units south of it end.
    const auto walk = [&](CreatureContact contact) {
        Vec3 at{0, 0, -10};
        for (s32 step = 0; step < 64; ++step) {
            at = opponents.resolveMovement(player, at, at + Vec3{0, 0, 0.25f}, contact).to;
        }
        return at;
    };
    // The stop holds where it began the step that would end at the whole width, 4.5. Without
    // Auto Attack the point the step is put out to lies there too, the body's width being a
    // whole number, so nothing of it is left to go in.
    for (const CreatureContact contact : {kAuto, kCharge, CreatureContact{}}) {
        CAPTURE(contact.autoAttack, contact.charging);
        CHECK(walk(contact) == Vec3{0, 0, -4.75f});
    }
    // The step's pick is the boss's body, named by its part's id rather than a great one's slot.
    const ItemContact met =
        opponents.collideItems(player, {0, 0, -4.75f}, {0, 0, -4.5f}, player.reach());
    REQUIRE(met.critter);
    CHECK(met.boss);
    CHECK(met.critter->id == Bosses::kTargetId);
    CHECK(met.critter->radius == 3.0f);
    // A stopped step keeps its rise and leaves nothing to push; one passing clear of the whole
    // width goes on.
    const CreatureStep stopped =
        opponents.resolveMovement(player, {0, 0, -4.75f}, {0, 0.5f, -4.5f}, kAuto);
    CHECK(stopped.to == Vec3{0, 0.5f, -4.75f});
    CHECK(stopped.away == Vec3{0});
    CHECK(opponents.resolveMovement(player, {4.6f, 0, -1}, {4.6f, 0, -0.75f}, kAuto).to ==
          Vec3{4.6f, 0, -0.75f});
    opponents.close();
}

TEST_CASE("under Auto Attack a creature is met by the stop alone, not slid round",
          "[level-opponents][collision][auto-attack-stop]") {
    // With Auto Attack on, PlayerMotion zeroes a step whose end PlayerCollideItems finds against
    // a creature and never slides it along one (pmotion.c 1412-1414, 0x80082820-0x8008283C). Met
    // at a slant, the golem's solid part holds the player where the stop's own test first meets
    // a step, whatever measure that test takes, and not where a slide round its edge would.
    const auto root = writeContactGolem(4);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.critters().open(device, root, nullptr, {}, 'G');
    REQUIRE(opponents.critters().spawnGolem(Vec3{0}, 0));
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    constexpr CreatureContact kAuto{.autoAttack = true};
    // Whether a step of the feet meets a solid part or the body as the stop meets them: about the
    // collision centre, by the character's whole width.
    const Vec3 lift{0, BodyCollision::contactHeight(player), 0};
    const auto volumes = opponents.critters().targets(true);
    const auto meets = [&](const Vec3& from, const Vec3& to) {
        return std::ranges::any_of(volumes, [&](const MissileTarget& volume) {
            const ContactCylinder cylinder = BodyCollision::critterContact(volume, player.reach());
            return movementTouchesBody(from + lift, to + lift, cylinder.centre, cylinder.radius,
                                       cylinder.halfHeight);
        });
    };
    // Quarter steps in toward the part's middle, (0, 4, 3), from ten off it at a bearing of
    // atan(0.76), the body lying behind the part.
    const Vec3 way = -glm::normalize(Vec3{0.76f, 0, 1});
    const Vec3 step = 0.25f * way;
    const Vec3 start = Vec3{0, 0, 3} - 10.0f * way;
    constexpr s32 kSteps = 64;
    Vec3 held = start;
    s32 taken = 0;
    for (; taken < kSteps && !meets(held, held + step); ++taken) {
        held += step;
    }
    REQUIRE(taken > 0);
    REQUIRE(taken < kSteps);
    Vec3 at = start;
    for (s32 i = 0; i < kSteps; ++i) {
        at = opponents.resolveMovement(player, at, at + step, kAuto).to;
    }
    CAPTURE(taken, at.x, at.z, held.x, held.z);
    CHECK(at == held);
    opponents.close();
}

TEST_CASE("a step that a wall puts out into a creature's reach is refused, with Auto Attack or "
          "without",
          "[level-opponents][collision][auto-attack-stop][auto-attack-off]") {
    // The port puts a step back out of the level's walls after the creatures are met, where the
    // original meets them along the step the walls leave (pmotion.c 1119-1368); so they are met
    // again along that step, and one it would end in reach of keeps the player where it stood
    // but for the step's rise, as the wall met and Auto Attack's stop both do there
    // (0x80082820-0x8008283C). A charge runs on into one of the swarm at three quarters of the
    // step instead (0x80082724-0x80082760).
    const auto root = writeContactGolem(6.25f); // the part over the band: the body alone counts
    writeMeleeEnemy(root, kGruntKind);
    const auto stage = test::sampleLevel("auto-attack-wall-push");
    writeTextFile(stage / "world.json", R"({"objects":[
      {"name":"GROUND","position":[0,0,0],"flags":4},
      {"name":"WALL","position":[0,0,0],"flags":2}]})");
    writeTextFile(stage / "collision.json", R"({"objects":[
      {"object":0,"normals":[0,1,0,0,1,0],
       "vertices":[-10,0,-10,10,0,-10,10,0,10,-10,0,-10,10,0,10,-10,0,10]},
      {"object":1,"normals":[-1,0,0,-1,0,0],
       "vertices":[4,0,-5,4,5,-5,4,5,5,4,0,-5,4,5,5,4,0,5]}]})");
    test::FakeRenderDevice device;
    LevelWorld world;
    LevelRef level;
    level.name = "test";
    level.items = "missing";
    REQUIRE(world.load(device, stage, level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    const PlayerActor& player = players[0].actor;
    const Vec3 from{2, 0, -2};
    players[0].actor.spawn(0, {}, nullptr, from, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    const CreatureContact contact = GENERATE(
        CreatureContact{.autoAttack = true}, CreatureContact{}, CreatureContact{.walled = true},
        CreatureContact{.charging = true}, CreatureContact{.autoAttack = true, .charging = true});
    CAPTURE(contact.autoAttack, contact.charging, contact.walled);
    // A step into the wall at a slant is put back out of it to the character's whole width.
    const Vec3 into{3.5f, 0, 2};
    const Vec3 out = opponents.resolveMovement(player, from, into, contact).to;
    REQUIRE(out.x == Catch::Approx(4 - player.reach()));
    REQUIRE(out.z == Catch::Approx(into.z));
    const auto met = [&](const Vec3& start, const Vec3& end) {
        const ItemContact pick = opponents.collideItems(player, start, end, player.reach());
        return pick.enemy.has_value() || pick.critter.has_value();
    };
    const auto spawnGrunt = [&](const Vec3& at) {
        REQUIRE(opponents.enemies().loadKind(kGruntKind));
        REQUIRE(opponents.enemies().spawn(
            EnemySpawn{.kind = kGruntKind, .position = at, .placed = true, .asleep = true}, {}));
    };
    // Beside where the wall puts the step out stands a golem's body, two wide with the
    // character's width, or a grunt, three wide with it; the step itself passes clear of either.
    SECTION("a great one's body") {
        REQUIRE(opponents.critters().spawnGolem({1, 0, 2}, 0, 'G'));
        REQUIRE_FALSE(met(from, into));
        REQUIRE(met(from, out));
        CHECK(opponents.resolveMovement(player, from, into, contact).to ==
              Vec3{from.x, into.y, from.z});
    }
    SECTION("one of the swarm") {
        spawnGrunt({-0.2f, 0, 2});
        REQUIRE_FALSE(met(from, into));
        REQUIRE(met(from, out));
        const CreatureStep step = opponents.resolveMovement(player, from, into, contact);
        CHECK(step.away == Vec3{0});
        if (contact.charging) {
            CHECK(step.to.x == Catch::Approx(from.x + 0.75f * (out.x - from.x)));
            CHECK(step.to.y == into.y);
            CHECK(step.to.z == Catch::Approx(from.z + 0.75f * (out.z - from.z)));
        } else {
            CHECK(step.to == Vec3{from.x, into.y, from.z});
        }
    }
    // A grunt by the wall, a step ending 2.21 off its middle: without Auto Attack the step is
    // trimmed back toward the point 2.5 off it, at (2.81, 3.64), which lies 0.31 into the wall's
    // width; put out of the wall, it is met again and held where it began. With Auto Attack, or
    // the wall met, it stops at once, and a charge runs on through the grunt at three quarters.
    SECTION("one of the swarm met by a step trimmed into the wall") {
        spawnGrunt({3.6f, 0, 6});
        const Vec3 start{2.4f, 0, 2.6f};
        const Vec3 end{2.9f, 0, 3.9f};
        REQUIRE_FALSE(met(start, start));
        REQUIRE(met(start, end));
        const CreatureStep step = opponents.resolveMovement(player, start, end, contact);
        CHECK(step.away == Vec3{0});
        if (contact.charging) {
            CHECK(step.to.x == Catch::Approx(start.x + 0.75f * (end.x - start.x)));
            CHECK(step.to.z == Catch::Approx(start.z + 0.75f * (end.z - start.z)));
        } else {
            CHECK(step.to == start);
        }
    }
    opponents.close();
}

TEST_CASE("a step that a generator puts out into one of the swarm's reach is refused, or run on "
          "into it by a charge",
          "[level-opponents][collision][generator-collision][auto-attack-off]") {
    // The original holds a step off the level's item boxes before it meets the creatures
    // (PlayerCollideEnemies' first pass, pmotion.c 1124-1135, then PlayerCollideItems, 1357-1368);
    // the port's generators put the step out after them, so a step they move is met again. A
    // step slanting into a generator's face clear of a grunt beside it is put out along the face
    // to within the grunt's reach: it is held where it began, and a charge runs on through the
    // grunt at three quarters of the step the box leaves (0x80082724-0x80082760).
    const auto root = test::scratchDirectory("level-opponents-generator-push");
    writeMeleeEnemy(root, kGruntKind);
    writeTextFile(root / "MONSTERS/GRU/objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
      {"index":1,"name":"GEN_GRU1L1","file":"body.obj","meshTriangles":1}]})");
    test::convertModelFixture(root / "MONSTERS/GRU");
    writeTextFile(root / "world.json", R"({"objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,
        "xSize":3,"zSize":1,"hitPoints":10}],
      "itemInstances":[{"info":0,"position":[0,0,0],"rotation":[0,0,0],
        "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    WorldLayout layout;
    REQUIRE(layout.load(root));
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 4, {}, 1);
    REQUIRE(opponents.generators().bind(device, layout, enemies, nullptr, {}, 1));
    REQUIRE(opponents.generators().count() == 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn(
        EnemySpawn{.kind = kGruntKind, .position = {3, 0, -3.5f}, .placed = true, .asleep = true},
        {}));
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    const CreatureContact contact = GENERATE(
        CreatureContact{}, CreatureContact{.autoAttack = true}, CreatureContact{.walled = true},
        CreatureContact{.charging = true}, CreatureContact{.autoAttack = true, .charging = true});
    CAPTURE(contact.autoAttack, contact.charging, contact.walled);
    // The box's face stands at z -1, so the body is held at -2.5; the step ends 3.2 off the
    // grunt's middle, and the box leaves it 2.69 off.
    const Vec3 from{-2, 0, -4};
    const Vec3 to{0.5f, 0, -1.5f};
    const Vec3 held = opponents.itemStep(player, from, to);
    REQUIRE(held.x == Catch::Approx(0.5f));
    REQUIRE(held.z == Catch::Approx(-2.5f));
    REQUIRE_FALSE(opponents.collideItems(player, from, to, player.reach()).enemy);
    REQUIRE(opponents.collideItems(player, from, held, player.reach()).enemy);
    const CreatureStep step = opponents.resolveMovement(player, from, to, contact);
    CHECK(step.away == Vec3{0});
    if (contact.charging) {
        CHECK(step.to.x == Catch::Approx(from.x + 0.75f * (held.x - from.x)));
        CHECK(step.to.y == to.y);
        CHECK(step.to.z == Catch::Approx(from.z + 0.75f * (held.z - from.z)));
    } else {
        CHECK(step.to == from);
    }
    // Clear of the grunt, the box holds the step as before.
    const Vec3 west{-1, 0, -4};
    const CreatureStep along =
        opponents.resolveMovement(player, west, west + Vec3{0, 0, 2.5f}, contact);
    CHECK(along.to.x == Catch::Approx(-1));
    CHECK(along.to.z == Catch::Approx(-2.5f));
    CHECK(along.away == Vec3{0});
    opponents.close();
}

/** A boss of its own making whose body stands `wallRadius` wide and four high either side of
 * (0, 4, 1), its c.pos, a unit ahead of its feet, with a hand, a part not flagged solid, a unit
 * wide about (5, 1, 0). */
std::filesystem::path writeHandedBoss(f32 wallRadius = 2) {
    const auto root = test::scratchDirectory("level-opponents-handed-boss");
    const auto archive = root / "MONSTERS/CHIMERA";
    std::filesystem::create_directories(root / "critter");
    std::filesystem::create_directories(archive / "models");
    std::filesystem::create_directories(archive / "textures");
    writeTextFile(archive / "models/body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"models/body.obj","meshTriangles":1}]})");
    writeFile(archive / "textures/skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
      {"index":0,"name":"SKIN","file":"textures/skin.png","width":2,"height":2,"flags":0}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"BODY",
      "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]},
               {"name":"HAND","object":"BODY","parent":0,"position":[5,1,0]}],
      "sequences":[{"name":"READY","frames":30}]}]})");
    writeTextFile(root / "critter/CHIMERA.json", std::format(R"({{
      "descriptors":[{{"prefix":"BODY","name":"CHIMERA","type":4}}],
      "types":[{{"moveCount":1,"maxHealth":1000,"radius":4,"wallRadius":{},
                "originOffset":[0,4,1],"colCount":1}}],
      "nodes":[{{"nodeName":"HAND","position":[0,0,0],"radius":1,"flags":0}}],
      "moves":[{{"name":"READY","anim":"READY","type":32,"priority":512,"interrupt":20}}]}})",
                                                             wallRadius));
    return root;
}

TEST_CASE("under Auto Attack a step passes a boss's hand clear of its body",
          "[level-opponents][collision][auto-attack-stop]") {
    // CritterMoveNodeCol meets only parts flagged solid, and no boss part is, so a boss is met by
    // its body alone (critter.c 5689, 5826-5848); with Auto Attack on, nothing else of it holds
    // a step or turns it aside (pmotion.c 1412-1414).
    const auto root = writeHandedBoss();
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.bosses().open(device, root, nullptr, {}, 'A');
    REQUIRE(opponents.bosses().spawn(boss_type::kChimera, Vec3{0}, 0));
    const auto solid = opponents.bosses().targets(true);
    REQUIRE(solid.size() == 1);
    const MissileTarget& body = solid.front();
    const auto parts = opponents.bosses().targets();
    REQUIRE(parts.size() == 2);
    const MissileTarget& hand = parts.front();
    REQUIRE(hand.node == 0);
    REQUIRE(hand.base.x == Catch::Approx(5));
    REQUIRE(hand.base.y == Catch::Approx(0));
    REQUIRE(hand.base.z == Catch::Approx(0).margin(1e-5));
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    REQUIRE(body.base.x == Catch::Approx(0).margin(1e-5));
    REQUIRE(player.reach() + body.radius < hand.base.x);
    constexpr CreatureContact kAuto{.autoAttack = true};
    // Quarter steps north along the hand's line, clear of the body's whole width, go on through
    // it untouched.
    Vec3 at{5, 0, -8};
    bool untouched = true;
    for (s32 step = 0; step < 64; ++step) {
        const Vec3 wanted = at + Vec3{0, 0, 0.25f};
        at = opponents.resolveMovement(player, at, wanted, kAuto).to;
        untouched = untouched && at == wanted;
    }
    CAPTURE(at.x, at.z);
    CHECK(untouched);
    CHECK(at == Vec3{5, 0, 8});
    opponents.close();
}

TEST_CASE("without Auto Attack a step into one of the swarm is trimmed toward the original's ring, "
          "never slid round it",
          "[level-opponents][collision][auto-attack-off]") {
    // With Auto Attack off, PlayerCollideItems sets the point a step that meets one body is put
    // out to: its end pushed out from the body's coll_pos to the whole width and the body's
    // radius cut to a whole number, by the fast length; with two met, where the step began.
    // PlayerCollideWalls then trims each ground axis of the step that heads past that point back
    // to it, and leaves the way to it along any other axis to the push velocity (pmotion.c
    // 4195-4232, 3262-3302; fctiwz at 0x80087D40). A grunt is met within 3 of its middle and puts
    // a step out to 2.5.
    const auto root = test::scratchDirectory("level-opponents-auto-attack-off");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto spawn = [&](const Vec3& at) {
        return enemies.spawn(
            EnemySpawn{.kind = kGruntKind, .position = at, .placed = true, .asleep = true}, {});
    };
    const auto grunt = spawn({0, 0, 0});
    REQUIRE(grunt);
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    REQUIRE(player.reach() + enemies.radiusOf(*grunt) == 3);
    // A step ending within the reach short of that point keeps none of its way in, and leaves the
    // way on to the point to the push.
    CreatureStep met = opponents.resolveMovement(player, {0, 0, -3.2f}, {0, 0, -2.9f});
    CHECK(met.to == Vec3{0, 0, -3.2f});
    CHECK(met.away.x == 0);
    CHECK(met.away.y == 0);
    CHECK(met.away.z == Catch::Approx(0.4f));
    // One heading past it gives up the way past, and leaves nothing.
    met = opponents.resolveMovement(player, {0, 0, -2.6f}, {0, 0, -2.3f});
    CHECK(met.to.x == 0);
    CHECK(met.to.z == Catch::Approx(-2.5f));
    CHECK(met.away == Vec3{0});
    // Off the line each axis goes its own way: the way out across is left to the push, and the
    // way in trimmed, to a point measured by the fast length (fqdist(0.5, 2.2) is 2.262, where
    // the true length 2.2561 would put it at -2.4378, 0.0541 across).
    met = opponents.resolveMovement(player, {0.5f, 0, -2.6f}, {0.5f, 0, -2.2f});
    CHECK(met.to.x == 0.5f);
    CHECK(met.to.z == Catch::Approx(-2.43148f).margin(1e-4));
    CHECK(met.away.x == Catch::Approx(0.05261f).margin(1e-4));
    CHECK(met.away.z == 0);
    // Standing still on a floor that has not moved, a body a grunt has come up to is held as it
    // stands, not pushed out (PlayerCollideFloor's 0, which counts as a wall, pmotion.c
    // 4391-4398); one whose floor has risen under it is put out to the point like any other step.
    met = opponents.resolveMovement(player, {0, 0, -2}, {0, 0, -2}, {.walled = true});
    CHECK(met.to == Vec3{0, 0, -2});
    CHECK(met.away == Vec3{0});
    met = opponents.resolveMovement(player, {0, 0, -2}, {0, 0.5f, -2});
    CHECK(met.to == Vec3{0, 0.5f, -2});
    CHECK(met.away.x == 0);
    CHECK(met.away.z == Catch::Approx(-0.5f));
    // A step that meets two is held where it began, with nothing left over.
    REQUIRE(spawn({-2.4f, 0, 0}));
    REQUIRE(opponents.collideItems(player, {-1.2f, 0, -3.2f}, {-1.2f, 0, -2.6f}, player.reach())
                .count == 2);
    met = opponents.resolveMovement(player, {-1.2f, 0, -3.2f}, {-1.2f, 0, -2.6f});
    CHECK(met.to == Vec3{-1.2f, 0, -3.2f});
    CHECK(met.away == Vec3{0});
    opponents.close();
}

TEST_CASE("without Auto Attack a step the walls or the floor held stops dead at one of the swarm, "
          "with nothing left to push",
          "[level-opponents][collision][auto-attack-off]") {
    // A wall met, or a floor that refused the step or pulled it back from an edge, sets
    // wallResult (fn_80088714; PlayerCollideFloor's answers but 1, pmotion.c 1240-1242), and a
    // step with it set that meets a creature loses its way along the ground, as under Auto
    // Attack, instead of going to PlayerCollideWalls (1412-1417). Each step below is one the
    // trim would take in or push out.
    const auto root = test::scratchDirectory("level-opponents-walled-step");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.spawn(
        EnemySpawn{.kind = kGruntKind, .position = {0, 0, 0}, .placed = true, .asleep = true}, {}));
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    struct Step {
        Vec3 from;
        Vec3 to;
    };
    for (const Step& step : {Step{{0, 0, -3.2f}, {0, 0, -2.9f}}, Step{{0, 0, -2.6f}, {0, 0, -2.3f}},
                             Step{{0.5f, 0, -2.6f}, {0.5f, 0.25f, -2.2f}}}) {
        CAPTURE(step.from.x, step.from.z, step.to.x, step.to.z);
        const Vec3 stopped{step.from.x, step.to.y, step.from.z};
        const CreatureStep trimmed = opponents.resolveMovement(player, step.from, step.to);
        REQUIRE((trimmed.to != stopped || trimmed.away != Vec3{0}));
        const CreatureStep met =
            opponents.resolveMovement(player, step.from, step.to, {.walled = true});
        CHECK(met.to == stopped);
        CHECK(met.away == Vec3{0});
    }
    // Clear of the swarm, the walls and the floor have had the step already: it goes on.
    const Vec3 clear{6, 0, -6};
    CHECK(opponents.resolveMovement(player, clear, clear + Vec3{0.3f, 0, 0}, {.walled = true}).to ==
          clear + Vec3{0.3f, 0, 0});
    opponents.close();
}

TEST_CASE("without Auto Attack a step is trimmed toward a boss's body and passes its hand",
          "[level-opponents][collision][auto-attack-off]") {
    // No boss part is solid, so CritterMoveNodeCol meets a boss by its body (critter.c 5689,
    // 5826-5848), and the step is put out from its c.pos to the whole width and its wallRadius
    // cut to a whole number (pmotion.c 4201-4219; fctiwz at 0x80087D08): a body two and a half
    // wide about (0, 1), a unit ahead of its feet, meets the collision centre at 4 from there and
    // puts the step out to 3.5 from there, at z -2.5. Measured from the feet, the first step
    // below would leave no push and the second would be held where it began. Its hand, clear of
    // the body, neither holds a step nor turns it aside.
    const auto root = writeHandedBoss(2.5f);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.bosses().open(device, root, nullptr, {}, 'A');
    REQUIRE(opponents.bosses().spawn(boss_type::kChimera, Vec3{0}, 0));
    const auto solid = opponents.bosses().targets(true);
    REQUIRE(solid.size() == 1);
    REQUIRE(solid.front().radius == 2.5f);
    REQUIRE(solid.front().base.x == Catch::Approx(0).margin(1e-5));
    REQUIRE(solid.front().base.z == Catch::Approx(1));
    REQUIRE(opponents.bosses().fighter().position() == Vec3{0});
    PlayerActor player;
    player.spawn(0, {}, nullptr, {}, 0);
    REQUIRE(player.reach() == 1.5f);
    CreatureStep met = opponents.resolveMovement(player, {0, 0, -3.25f}, {0, 0, -2.75f});
    CHECK(met.to == Vec3{0, 0, -3.25f});
    CHECK(met.away.x == 0);
    CHECK(met.away.z == Catch::Approx(0.25f));
    met = opponents.resolveMovement(player, {0, 0, -2.75f}, {0, 0, -2.25f});
    CHECK(met.to.x == 0);
    CHECK(met.to.z == Catch::Approx(-2.5f));
    CHECK(met.away == Vec3{0});
    Vec3 at{5, 0, -8};
    bool untouched = true;
    for (s32 step = 0; step < 64; ++step) {
        const Vec3 wanted = at + Vec3{0, 0, 0.25f};
        met = opponents.resolveMovement(player, at, wanted);
        untouched = untouched && met.to == wanted && met.away == Vec3{0};
        at = met.to;
    }
    CAPTURE(at.x, at.z);
    CHECK(untouched);
    CHECK(at == Vec3{5, 0, 8});
    opponents.close();
}

TEST_CASE("great ones hold a player at the original's stand-off",
          "[level-opponents][collision][critter-contact][assets]") {
    // Whatever part or body a step meets holds the player where that step began: the point the
    // step is put out to lies about the great one's c.pos, within its parts (pmotion.c
    // 4195-4232). So the player's collision centre stands a whole width (col_radius) out from it
    // across, or less than a step further, measured as the original's line-cylinder test
    // measures it, by fqdist (combat.c 549-555). A castle or Underworld golem's head, held
    // higher than that width over the collision centre, no longer holds the player back.
    const auto root = test::assetOrSkip("CRITTER/GOLEM.WAD").parent_path().parent_path();
    using test::StandingGreatOne;
    const auto one =
        GENERATE(StandingGreatOne{CombatantKind::Golem, 'A', "MONSTERS/GOLEM/LEVELA/ANIM.PS2"},
                 StandingGreatOne{CombatantKind::Golem, 'G', "MONSTERS/GOLEM/LEVELG/ANIM.PS2"},
                 StandingGreatOne{CombatantKind::Golem, 'F', "MONSTERS/GOLEM/LEVELF/ANIM.PS2"},
                 StandingGreatOne{CombatantKind::Golem, 'I', "MONSTERS/GOLEM/LEVELI/ANIM.PS2"},
                 StandingGreatOne{CombatantKind::Gargoyle, 'B', "MONSTERS/GAR_EAGL/ANIM.PS2"},
                 StandingGreatOne{CombatantKind::General, 'G', "MONSTERS/GENERAL/LEVELG/ANIM.PS2"});
    test::assetOrSkip(one.archive);
    CAPTURE(static_cast<s32>(one.kind), one.realm);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    auto& critters = opponents.critters();
    critters.open(device, root, nullptr, {}, one.realm);
    const auto id = critters.spawn(one.kind, Vec3{0}, 0);
    REQUIRE(id);
    PlayerActor player;
    player.spawn(0, {}, nullptr, {0, 0, 30}, 0);
    constexpr f32 kStep = 0.25f;
    const auto cut = test::walkedInto(opponents, player, {0, 0, -kStep});
    REQUIRE(cut);
    const Vec3 stop = *cut;
    const Vec3& anchor = critters.positionOf(*id);
    CAPTURE(stop.x, stop.z, approximateFlatLength(stop - anchor));
    const f32 centre = stop.y + player.followPoint().y - player.position().y;
    std::optional<f32> nearest;
    for (const MissileTarget& volume : critters.targets(true)) {
        const f32 middle = volume.base.y + 0.5f * volume.height;
        if (std::abs(centre - middle) > player.reach() + 0.5f * volume.height) {
            continue;
        }
        const f32 gap = approximateFlatLength(stop - volume.base) - volume.radius;
        CAPTURE(volume.node, gap);
        CHECK(gap >= player.reach() - 2e-3f);
        nearest = nearest ? std::min(*nearest, gap) : gap;
    }
    REQUIRE(nearest);
    CHECK(*nearest >= player.reach() - 2e-3f);
    CHECK(*nearest <= player.reach() + kStep + 2e-3f);
    opponents.close();
}

TEST_CASE("the town's IT stands for a party of three, with no body of its own",
          "[level-opponents][it][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG3/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G3");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    const auto countIt = [](const LevelOpponents& opponents) {
        s32 found = 0;
        for (s32 id = 0; id < Enemies::kMost; ++id) {
            if (opponents.enemies().alive(id) && opponents.enemies().kindOf(id) == kItKind) {
                ++found;
            }
        }
        return found;
    };
    for (const usize party : {usize{1}, usize{3}}) {
        CAPTURE(party);
        ItemArchive weapons;
        EffectTrees effects;
        LevelSoundscape audio;
        std::vector<PlayerRuntime> players(party);
        for (usize i = 0; i < party; ++i) {
            players[i].actor.spawn(static_cast<s32>(i), {}, nullptr, Vec3{0, 0, 0}, 0);
        }
        LevelOpponents opponents;
        opponents.open({device, world, weapons, effects, audio, root, 1}, players);
        CHECK(countIt(opponents) == (party >= 3 ? 1 : 0));
        opponents.close();
    }
}

TEST_CASE("a level set up for a larger party places for it what that party would meet, but IT",
          "[level-opponents][party-count][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG3/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G3");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    // What a level opened for `party` players, set up for `count`, places: its waiting
    // placements by kind, and how many statues it stands.
    const auto open = [&](usize party, std::optional<s32> count) {
        ItemArchive weapons;
        EffectTrees effects;
        LevelSoundscape audio;
        std::vector<PlayerRuntime> players(party);
        for (usize i = 0; i < party; ++i) {
            players[i].actor.spawn(static_cast<s32>(i), {}, nullptr, Vec3{0, 0, 0}, 0);
        }
        LevelOpponents opponents;
        opponents.setPartyCount(count);
        opponents.open({device, world, weapons, effects, audio, root, 1, true}, players);
        std::map<s32, s32> kinds;
        for (const auto& placement : opponents.placements().roster()) {
            ++kinds[placement.kind];
        }
        const usize statues = opponents.statues().count();
        opponents.close();
        return std::pair{kinds, statues};
    };
    const auto alone = open(1, std::nullopt).first;
    for (const s32 count : {2, 3, 4}) {
        CAPTURE(count);
        auto [party, partyStatues] = open(static_cast<usize>(count), std::nullopt);
        const auto [setUp, setUpStatues] = open(1, count);
        // The generals and golems placed for a larger party stand for it, but IT waits for a
        // second player present to tag.
        CHECK(setUp.at(kGeneralEnemyKind) > alone.at(kGeneralEnemyKind));
        CHECK(setUpStatues == partyStatues);
        CHECK(party[kItKind] == (count >= 3 ? 1 : 0));
        CHECK_FALSE(setUp.contains(kItKind));
        party.erase(kItKind);
        CHECK(setUp == party);
    }
}

TEST_CASE("a boss takes the share of harm of the party its level is set up for",
          "[level-opponents][party-count][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G5");
    REQUIRE(level.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    // A lone player strikes the waking Lich once its first update has counted the party.
    const auto harm = [&](std::optional<s32> count) {
        ItemArchive weapons;
        EffectTrees effects;
        LevelSoundscape audio;
        std::array<PlayerRuntime, 1> players;
        players[0].actor.spawn(0, {}, nullptr, {0, 0, 20}, 0);
        LevelOpponents opponents;
        opponents.setPartyCount(count);
        opponents.open({device, world, weapons, effects, audio, root, 1}, players);
        opponents.bosses().wake();
        players[0].actor.place(*opponents.bosses().position() + Vec3{0, 0, 20});
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
        EnemyHit hit;
        hit.player = 0;
        hit.damage = 20;
        const f32 dealt = opponents.bosses().hurt(hit);
        opponents.close();
        return dealt;
    };
    const f32 alone = harm(std::nullopt);
    REQUIRE(alone > 0.0f);
    for (const s32 count : {2, 3, 4}) {
        CAPTURE(count);
        CHECK(
            harm(count) ==
            Catch::Approx(alone * Combatant::kBossShares[static_cast<usize>(count)]).margin(0.001));
    }
}

TEST_CASE("Trenches placed archers keep firing after their first arrow",
          "[level-opponents][battle-archer][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELH1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("H1");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    Enemies& enemies = opponents.enemies();
    s32 archer = -1;
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        if (enemies.alive(id) && enemies.variantOf(id) == kArcherStrength &&
            enemies.algorithmOf(id) == kThrowWay) {
            archer = id;
            break;
        }
    }
    REQUIRE(archer >= 0);
    EnemyView player;
    player.player = 0;
    player.position = enemies.positionOf(archer) + Vec3{0, 0, 25};
    player.radius = 1;
    player.height = 6;
    const std::array party{player};
    EnemyMissiles missiles;
    s32 releases = 0;
    for (s32 frame = 0; frame < 180; ++frame) {
        enemies.update(2, 1.0f / 30, party, {}, &missiles);
        if (enemies.animatorOf(archer)->threw()) {
            ++releases;
        }
    }
    CHECK(releases >= 2);
    usize arrows = 0;
    for (usize i = 0; i < missiles.count(); ++i) {
        arrows += missiles.missile(i).shooter == archer ? 1U : 0U;
    }
    CHECK(arrows >= 2);
    opponents.close();
}

TEST_CASE("the placed enemies stand only once the camera comes to see them",
          "[level-opponents][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {24.375f, 0.0078125f, 2.5f}, 0);
    LevelOpponents::Resources resources{device, world, weapons, effects, audio, root, 1};
    resources.standOnSight = true;
    opponents.open(resources, players);
    CHECK(opponents.enemies().count() == 0);
    const usize waiting = opponents.pendingPlacements();
    REQUIRE(waiting > 0);
    // A camera looking at nothing stands nothing.
    ViewVolume nowhere;
    nowhere.position = Vec3{0.0f, -1000.0f, 0.0f};
    nowhere.forward = Vec3{0.0f, -1.0f, 0.0f};
    opponents.watch(nowhere, nowhere.position);
    CHECK(opponents.pendingPlacements() == waiting);
    // Over a one-player grunt, looking down from close by: it stands, and the rest wait.
    // The first placement is Death, whose native archive makes it a touch-woken statue.
    const std::vector<ItemInfo>& infos = world.layout().itemInfos();
    std::optional<Vec3> spot;
    for (const ItemInstance& instance : world.layout().itemInstances()) {
        if (instance.info >= 0 &&
            infos[static_cast<usize>(instance.info)].type == ItemInfo::kPlacedEnemy &&
            infos[static_cast<usize>(instance.info)].name == "GRU" && instance.minPlayers == 1) {
            spot = instance.position;
            break;
        }
    }
    REQUIRE(spot.has_value());
    ViewVolume overhead;
    overhead.position = *spot + Vec3{0.0f, 10.0f, 0.0f};
    overhead.forward = Vec3{0.0f, -1.0f, 0.0f};
    overhead.up = Vec3{0.0f, 0.0f, 1.0f};
    opponents.watch(overhead, *spot);
    CHECK(opponents.pendingPlacements() < waiting);
    CHECK(opponents.pendingPlacements() > 0);
    CHECK(opponents.enemies().count() + opponents.critters().count() > 0);
    opponents.close();
}

TEST_CASE("a placement set on a flying platform is seen and born where the platform is",
          "[level-opponents][placed-platform][assets]") {
    // The Grounds' general (instance 98) is authored on the deck of J2FLOOR_FLY1 (object 976),
    // which carries it off within a second and brings it back each round. AddItemSub parents
    // the item to the deck, so it is neither seen nor born floating where it was authored.
    const auto root =
        test::assetOrSkip("LEVELS/LEVELJ2/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("J2")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {0, 0, 0}, 0);
    LevelOpponents::Resources resources{device, world, weapons, effects, audio, root, 1};
    resources.standOnSight = true;
    opponents.open(resources, players);
    const Vec3 authored = world.layout().itemInstances().at(98).position;
    const auto roster = opponents.placements().roster();
    const auto bound = std::ranges::find_if(roster, [&](const PlacedEnemies::Placement& p) {
        return std::abs(p.spawn.position.x - authored.x) < 0.1f &&
               std::abs(p.spawn.position.z - authored.z) < 0.1f;
    });
    REQUIRE(bound != roster.end());
    CHECK(bound->kind == kGeneralEnemyKind);
    CHECK(bound->support == 976); // J2FLOOR53#0, the deck
    // The platform waits on its call pad (instance 313); two seconds after it is stepped on,
    // the deck has flown off with the spot.
    usize call = world.triggers().size();
    for (usize i = 0; i < world.triggers().size(); ++i) {
        if (world.triggers().trigger(i).instance == 313) {
            call = i;
        }
    }
    REQUIRE(call < world.triggers().size());
    world.startTriggers({});
    std::vector<TriggerVisitor> party{
        TriggerVisitor{.position = world.triggers().trigger(call).spot, .party = 0}};
    for (s32 tick = 0; tick < 60; ++tick) {
        world.update(1.0f / 30);
        world.updateTriggers(1.0f / 30, party);
        opponents.syncFloors();
        party[0].position = Vec3{0, -1000, 0}; // stepped off
    }
    CHECK(world.triggers().opened(962));
    const auto deck = world.collision().objectTransform(976);
    REQUIRE(deck);
    const Vec3 riding{*deck * bound->supportLocal[3]};
    CHECK(glm::distance(riding, authored) > 5.0f);
    const auto lookDownAt = [](const Vec3& spot) {
        ViewVolume view;
        view.position = spot + Vec3{0.0f, 10.0f, 0.0f};
        view.forward = Vec3{0.0f, -1.0f, 0.0f};
        view.up = Vec3{0.0f, 0.0f, 1.0f};
        return view;
    };
    const usize waiting = opponents.pendingPlacements();
    opponents.watch(lookDownAt(authored), authored);
    CHECK(opponents.pendingPlacements() == waiting); // nothing floats there
    CHECK(opponents.critters().count() == 0);
    opponents.watch(lookDownAt(riding), riding);
    CHECK(opponents.pendingPlacements() < waiting);
    CHECK(opponents.critters().count() >= 1);
    opponents.close();
}

TEST_CASE("Mothership Death rides its crane while dormant and throughout its awakening",
          "[level-opponents][critter-statues][statue-platform][k1-death-platform][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELK1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("K1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {0, -1000, 0}, 0);
    LevelOpponents::Resources resources{device, world, weapons, effects, audio, root, 1};
    resources.standOnSight = true;
    opponents.open(resources, players);
    const auto& loaded = opponents.statues();
    usize index = loaded.count();
    for (usize candidate = 0; candidate < loaded.count(); ++candidate) {
        const auto& placement = loaded.placement(candidate);
        if (placement.enemy && placement.support >= 0) {
            index = candidate;
            break;
        }
    }
    REQUIRE(index < loaded.count());
    const auto placement = loaded.placement(index);
    const Vec3 initial = loaded.positionOf(index);
    CAPTURE(placement.support, placement.instance.position.x, placement.instance.position.y,
            placement.instance.position.z);
    REQUIRE(world.collision().moving(placement.support));
    const auto& triggers = world.triggers();
    const auto targets = triggers.targets();
    const auto target = std::ranges::find_if(targets, [&](const auto& value) {
        return std::ranges::find(value.subtree, static_cast<usize>(placement.support)) !=
               value.subtree.end();
    });
    REQUIRE(target != targets.end());
    const LevelTrigger* call = nullptr;
    for (usize slot = 0; slot < triggers.size() && call == nullptr; ++slot) {
        if (triggers.trigger(slot).target == target->object) {
            call = &triggers.trigger(slot);
        }
    }
    REQUIRE(call != nullptr);
    CAPTURE(call->id, call->instance, target->object);
    world.startTriggers({});
    world.activateTrigger(call->id, WorldAnimator::Finish::Animated);
    constexpr f32 kStep = 1.0f / 30.0f;
    for (s32 tick = 0; tick < 30; ++tick) {
        world.update(kStep);
        world.updateTriggers(kStep, {});
        opponents.syncFloors();
    }
    const auto parent = world.collision().objectTransform(placement.support);
    REQUIRE(parent);
    const Vec3 expected{*parent * placement.supportLocal[3]};
    CHECK(glm::distance(loaded.positionOf(index), expected) < 0.001f);
    CHECK(glm::distance(expected, initial) > 1.0f);
    CHECK_FALSE(loaded.woken(index));

    // Use the exact loaded Death definition and art, without running unrelated
    // level AI. Its native ACTIVE duration remains unchanged while the crane moves.
    CritterStatues rising;
    REQUIRE(rising.add(device, loaded.archive(index), placement, &world.collision()));
    rising.wake(0);
    rising.update(2, kStep, {});
    REQUIRE(rising.rising(0));
    const Vec3 wakePoint = rising.positionOf(0);
    Vec3 birthPoint{};
    Vec3 birthDirection{};
    bool movedWhileRising = false;
    for (s32 tick = 0; tick < 300 && rising.count() != 0; ++tick) {
        world.update(kStep);
        world.updateTriggers(kStep, {});
        const auto now = world.collision().objectTransform(placement.support);
        REQUIRE(now);
        const Mat4 stood = *now * placement.supportLocal;
        birthPoint = Vec3{stood[3]};
        birthDirection = Vec3{stood[2]};
        movedWhileRising = movedWhileRising || glm::distance(birthPoint, wakePoint) > 0.1f;
        rising.update(2, kStep, {});
        if (rising.count() != 0) {
            CHECK(glm::distance(rising.positionOf(0), birthPoint) < 0.001f);
        }
    }
    REQUIRE(rising.count() == 0);
    CHECK(movedWhileRising);
    const auto births = rising.takeRisen();
    REQUIRE(births.size() == 1);
    REQUIRE(births[0].enemy);
    CHECK(glm::distance(births[0].instance.position, birthPoint) < 0.001f);
    CHECK(glm::distance(births[0].enemy->position, birthPoint) < 0.001f);
    CHECK(glm::distance(births[0].enemy->direction, birthDirection) < 0.001f);
    const auto born = opponents.enemies().spawn(*births[0].enemy, {});
    REQUIRE(born);
    // AddItemSub lifts the statue 0.1 above its deck; placed enemy birth settles
    // its feet on that deck instead, without changing the carried X/Z position.
    const Vec3 live = opponents.enemies().positionOf(*born);
    CHECK(live.x == Catch::Approx(birthPoint.x).margin(0.0001f));
    CHECK(live.z == Catch::Approx(birthPoint.z).margin(0.0001f));
    CHECK(live.y == Catch::Approx(birthPoint.y - ItemFigure::kFloorLift).margin(0.0001f));
    CHECK(opponents.enemies().floorOf(*born) == placement.support);
    rising.clear();
    opponents.close();
}

/** C2's tile room: eight tiles that rise together from their closed height to their open one
 * once the entrance pad #91 fires their chain, which ends by waking the golems standing on
 * them, 152 on C2ELEVI8 and 151 on C2ELEVJ6 (#473, #474). */
constexpr std::array<std::string_view, 8> kC2Tiles{"C2ELEVI5", "C2ELEVI6", "C2ELEVI7", "C2ELEVI8",
                                                   "C2ELEVJ5", "C2ELEVJ6", "C2ELEVJ7", "C2ELEVJ8"};
constexpr s32 kC2EntrancePad = 91;
constexpr std::array kC2Golems{Vec2{150.50f, -40.88f}, Vec2{150.69f, -22.00f}}; ///< 152, 151
constexpr f32 kC2SameSpot = 2.0f;      ///< how near its placement a golem standing still stays
constexpr f32 kC2SinkReach = 8.0f;     ///< past the tiles' travel, for a body left under a top
constexpr f32 kC2TileEdgeReach = 0.5f; ///< the golems stand where four tiles meet
constexpr f32 kC2Level = 0.01f;        ///< how near its floor's height a body stands on it
constexpr s32 kC2Seconds = 15;

TEST_CASE("C2's golems ride the tiles the room's entrance raises under them",
          "[level-opponents][critter-statues][statue-platform][c2-tile-golems][assets]") {
    // A rising tile is open to the players' own probes only (ProcessItemWobjs marks WorldObj
    // +0x35 for a kind without 8, 0x80062F40-0x80062F4C, and WorldCollide 0x8000D578 skips an
    // object only for a probe whose side mask meets that mark). A great one's floor probe has
    // side mask 2 (CritterCollideWorld 0x80035408, which CritterTranslate runs every update,
    // 0x8003AE38), so a golem stands on its tile's top as the tile rises, woken before the
    // tiles move or by their chain.
    const s32 hz = GENERATE(30, 60);
    const bool wokenFirst = GENERATE(false, true);
    CAPTURE(hz, wokenFirst);
    const auto root =
        test::assetOrSkip("LEVELS/LEVELC2/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("C2")));
    std::vector<s32> tiles;
    const auto& objects = world.layout().objects();
    for (usize i = 0; i < objects.size(); ++i) {
        if (std::ranges::find(kC2Tiles, objects[i].name) != kC2Tiles.end()) {
            tiles.push_back(static_cast<s32>(i));
        }
    }
    REQUIRE(tiles.size() == kC2Tiles.size());
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    // Nobody in reach for the golems to go for: they stand where they rise.
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {0, -1000, 0}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    world.startTriggers({});
    world.setPlayerCount(1);
    const LevelTriggers& triggers = world.triggers();
    usize pad = triggers.size();
    for (usize i = 0; i < triggers.size(); ++i) {
        if (triggers.trigger(i).instance == kC2EntrancePad) {
            pad = i;
        }
    }
    REQUIRE(pad < triggers.size());
    const std::array entrance{TriggerVisitor{.position = triggers.trigger(pad).spot, .party = 0}};
    const f32 step = 1.0f / static_cast<f32>(hz);
    test::ScriptedOpponents host;
    // PlayScene's order: the world, the opponents, then the triggers and what they carry.
    const auto advance = [&](std::span<const TriggerVisitor> visitors) {
        world.update(step);
        opponents.syncFloors();
        opponents.update(Critters::kTicksPerSecond / hz, step, {}, {}, host, host, host);
        world.updateTriggers(step, visitors);
        opponents.syncFloors();
    };
    const auto statueAt = [&](Vec2 spot) -> std::optional<usize> {
        const CritterStatues& statues = opponents.statues();
        for (usize i = 0; i < statues.count(); ++i) {
            const Vec3& placed = statues.placement(i).instance.position;
            if (statues.placement(i).kind == CombatantKind::Golem &&
                glm::distance(Vec2{placed.x, placed.z}, spot) < kC2SameSpot) {
                return i;
            }
        }
        return std::nullopt;
    };
    const auto golemAt = [&](Vec2 spot) -> std::optional<s32> {
        const Critters& critters = opponents.critters();
        for (s32 id = 0; id < Critters::kMost; ++id) {
            const Vec3& at = critters.positionOf(id);
            if (critters.alive(id) && critters.kindOf(id) == CombatantKind::Golem &&
                glm::distance(Vec2{at.x, at.z}, spot) < kC2SameSpot) {
                return id;
            }
        }
        return std::nullopt;
    };
    // Where a golem at its spot stands, as a statue (a tenth over its floor) or risen.
    const auto standing = [&](Vec2 spot) -> std::pair<Vec3, f32> {
        if (const auto statue = statueAt(spot)) {
            return {opponents.statues().positionOf(*statue), ItemFigure::kFloorLift};
        }
        const auto golem = golemAt(spot);
        REQUIRE(golem);
        return {opponents.critters().positionOf(*golem), 0.0f};
    };
    // The top of the room's tile under a body, however far below it the body was left.
    const auto tileTop = [&](const Vec3& at) {
        const auto top =
            world.collision().floorAt(at, kC2SinkReach, kC2SinkReach, kC2TileEdgeReach);
        REQUIRE(top);
        REQUIRE(std::ranges::find(tiles, top->object) != tiles.end());
        return *top;
    };
    const auto bothRisen = [&] {
        return std::ranges::all_of(kC2Golems, [&](Vec2 spot) { return golemAt(spot).has_value(); });
    };
    if (wokenFirst) {
        // As a blow before the entrance would: they rise on the tiles still down.
        for (const Vec2 spot : kC2Golems) {
            const auto statue = statueAt(spot);
            REQUIRE(statue);
            opponents.wakeStatue(*statue);
        }
        for (s32 frame = 0; frame < kC2Seconds * hz && !bothRisen(); ++frame) {
            advance({});
        }
        REQUIRE(bothRisen());
        for (const s32 tile : tiles) {
            REQUIRE_FALSE(triggers.opened(tile));
        }
    }
    // Each golem's tile, and how far its top stands over the tile's origin, which the tile
    // carries as it moves whatever stands on it.
    const auto originOf = [&](s32 tile) {
        const auto placement = world.collision().objectTransform(tile);
        REQUIRE(placement);
        return (*placement)[3].y;
    };
    std::array<FloorHit, kC2Golems.size()> closed{};
    std::array<f32, kC2Golems.size()> topOverOrigin{};
    for (usize i = 0; i < kC2Golems.size(); ++i) {
        const auto [at, lift] = standing(kC2Golems[i]);
        closed[i] = tileTop(at);
        topOverOrigin[i] = closed[i].y - originOf(closed[i].object);
        CHECK(at.y == Catch::Approx(closed[i].y + lift).margin(kC2Level));
    }
    const auto still = [&] {
        return bothRisen() && std::ranges::all_of(tiles, [&](s32 tile) {
                   return triggers.opened(tile) && triggers.settled(tile);
               });
    };
    s32 settling = hz / 2; // and half a second more once everything stands still
    for (s32 frame = 0; frame < kC2Seconds * hz && settling > 0; ++frame) {
        advance(entrance);
        for (usize i = 0; i < kC2Golems.size(); ++i) {
            const auto [at, lift] = standing(kC2Golems[i]);
            const f32 top = originOf(closed[i].object) + topOverOrigin[i];
            CAPTURE(frame, i, at.y, top);
            CHECK(at.y == Catch::Approx(top + lift).margin(kC2Level));
        }
        settling -= still() ? 1 : 0;
    }
    REQUIRE(still());
    const auto targets = triggers.targets();
    for (usize i = 0; i < kC2Golems.size(); ++i) {
        const auto target = std::ranges::find_if(
            targets, [&](const auto& candidate) { return candidate.object == closed[i].object; });
        REQUIRE(target != targets.end());
        const auto golem = golemAt(kC2Golems[i]);
        REQUIRE(golem);
        const Vec3& at = opponents.critters().positionOf(*golem);
        const FloorHit top = tileTop(at);
        CAPTURE(i, closed[i].y, top.y, at.y);
        CHECK(top.y == Catch::Approx(closed[i].y + target->openHeight - target->closedHeight));
        CHECK(at.y == Catch::Approx(top.y).margin(kC2Level));
    }
    opponents.close();
}

TEST_CASE("the tenth kill of what generators bred teaches to destroy generators, and no hit short "
          "of a kill counts",
          "[game][screens][level-opponents][help][generator-lesson]") {
    const auto root = test::scratchDirectory("brood-kills");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(2, {}, nullptr, {0, 0, 20}, 0);
    // Room for every body the case lays low, none of them retired in between.
    constexpr s32 kPool = 16;
    constexpr f32 kLethal = 1e6f;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, kPool, {.health = 1000}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    s32 spawned = 0;
    // A grunt a generator bred, or one the level placed, each set down beside the last.
    const auto spawn = [&](bool bred) {
        const Vec3 at{static_cast<f32>(++spawned) * 4, 0, 0};
        const auto id = opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind,
                                                             .tier = 1,
                                                             .position = at,
                                                             .generator = bred ? 0 : -1,
                                                             .placed = true},
                                                  {});
        REQUIRE(id.has_value());
        CHECK(opponents.enemies().bred(*id) == bred);
        return *id;
    };
    std::vector<s32> helps;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.help = [&](s32 id, usize player) {
        CHECK(player == 0);
        helps.push_back(id);
        return true;
    };
    const auto strike = [&](s32 id, f32 harm) {
        opponents.strikeEnemy(id, harm, 0, {0, 0, 1}, 2, players);
        // The live scene updates opponents each frame; settleRewards is only
        // called on portal departure and must not be needed to deliver lessons.
        opponents.update(1, 1.0f / 60.0f, players, {}, host, host, host);
    };
    // Hits that leave what a generator bred standing count for nothing, however many
    // (PlayerDamagedEnemy counts damage_enemy's kills), nor does killing what a level placed.
    const s32 standing = spawn(true);
    for (s32 i = 0; i < 20; ++i) {
        strike(standing, 5.0f);
    }
    REQUIRE(opponents.enemies().alive(standing));
    strike(spawn(false), kLethal);
    CHECK(opponents.broodKillsOf(2) == 0);
    for (s32 i = 0; i < 9; ++i) {
        strike(spawn(true), kLethal);
    }
    CHECK(opponents.broodKillsOf(2) == 9);
    CHECK(helps.empty());
    SECTION("normal updates deliver the tenth kill's lesson") {}
    SECTION("reopening discards a queued lesson and the previous party's count") {
        opponents.strikeEnemy(spawn(true), kLethal, 0, {0, 0, 1}, 2, players);
        opponents.close(); // the tenth kill queued a lesson, but it never reached an update
        opponents.open({device, world, weapons, effects, audio, root, 1}, players);
        opponents.enemies().open(device, root, nullptr, kPool, {.health = 1000}, 1);
        REQUIRE(opponents.enemies().loadKind(kGruntKind));
        CHECK(opponents.broodKillsOf(2) == 0);
        for (s32 i = 0; i < 9; ++i) {
            strike(spawn(true), kLethal);
        }
        CHECK(helps.empty());
    }
    strike(spawn(true), kLethal);
    CHECK(helps == std::vector<s32>{HelpMessages::kDestroyGenerators});
    opponents.settleRewards(players, host, host); // leaving cannot replay an already delivered tip
    CHECK(helps == std::vector<s32>{HelpMessages::kDestroyGenerators});
    opponents.close();
}

TEST_CASE("where a boss is fought, kills of what generators bred still count but teach nothing",
          "[game][level-opponents][help][generator-lesson]") {
    // PlayerDamagedEnemy counts the kill wherever it is and looks for no boss only before the
    // lesson (0x8002F334-0x8002F350).
    const auto root = test::sampleLevel("brood-kills-boss");
    writeMeleeEnemy(root, kGruntKind);
    std::filesystem::create_directories(root / "wdata");
    writeTextFile(root / "wdata/TEST.json", R"({"levels":[{"name":"TEST","bossType":42}]})");
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, LevelRef{"TEST", 0, "TEST", "", "", "", "", 0}));
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.level()->bossType >= 0);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(2, {}, nullptr, {0, 0, 20}, 0);
    constexpr s32 kKills = 12;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, kKills, {.health = 1000}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    std::vector<s32> helps;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.help = [&](s32 id, usize) {
        helps.push_back(id);
        return true;
    };
    for (s32 kill = 0; kill < kKills; ++kill) {
        const auto bred =
            opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind,
                                                 .tier = 1,
                                                 .position = {static_cast<f32>(kill) * 4, 0, 0},
                                                 .generator = 0,
                                                 .placed = true},
                                      {});
        REQUIRE(bred);
        opponents.strikeEnemy(*bred, 1e6f, 0, {0, 0, 1}, 2, players);
        opponents.update(1, 1.0f / 60.0f, players, {}, host, host, host);
    }
    CHECK(opponents.broodKillsOf(2) == kKills);
    CHECK(helps.empty());
    opponents.close();
}

TEST_CASE("the castle's golem and gargoyle stand as statues until walked into, struck or woken "
          "by the pad at the gargoyle's feet, then come alive where they stood",
          "[level-opponents][critter-statues][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GOLEM/LEVELA/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GAR_EAGL/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("A1")));
    world.setPlayerCount(1);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    const Vec3 golem{112.75f, 26.125f, 90.25f};
    const Vec3 gargoyle{-74.9765625f, 0.1015625f, 32.671875f};
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, golem + Vec3{20.0f, 0.0f, 0.0f}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    // For one player, the level's golem and gargoyle: neither stands as itself yet (its
    // generals, which have no statue, do).
    const auto standing = [&](CombatantKind kind) {
        std::optional<s32> found;
        for (s32 id = 0; id < Critters::kMost; ++id) {
            if (opponents.critters().alive(id) && opponents.critters().kindOf(id) == kind) {
                found = id;
            }
        }
        return found;
    };
    // The third item is the red Death's sleeping statue (placement strength 0).
    REQUIRE(opponents.statues().count() == 3);
    CHECK_FALSE(standing(CombatantKind::Golem).has_value());
    CHECK_FALSE(standing(CombatantKind::Gargoyle).has_value());
    const usize generals = opponents.critters().count();
    const auto statueNear = [&](const Vec3& at) {
        for (usize i = 0; i < opponents.statues().count(); ++i) {
            if (glm::distance(opponents.statues().positionOf(i), at) < 2.0f) {
                return std::optional<usize>{i};
            }
        }
        return std::optional<usize>{};
    };
    REQUIRE(statueNear(golem).has_value());
    REQUIRE(statueNear(gargoyle).has_value());
    CHECK(opponents.statues().placement(*statueNear(golem)).kind == CombatantKind::Golem);
    CHECK(opponents.statues().placement(*statueNear(gargoyle)).kind == CombatantKind::Gargoyle);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    const auto step = [&] { opponents.update(2, 1.0f / 30, players, {}, host, host, host); };
    // Standing well off, nothing changes. Walking into the golem's statue (its record's
    // radius of four) stops the player at it and wakes it.
    step();
    CHECK_FALSE(opponents.statues().woken(*statueNear(golem)));
    players[0].actor.place(golem + Vec3{4.5f, 0.0f, 0.0f});
    step();
    CHECK(opponents.statues().woken(*statueNear(golem)));
    CHECK(players[0].actor.position().x > golem.x + 4.5f);
    // Its ACTIVE sequence (fifteen frames at fifteen a second) plays out, and the golem
    // stands in its place, facing as the statue was placed.
    s32 rose = 0;
    for (s32 frame = 0; frame < 40 && statueNear(golem).has_value(); ++frame) {
        step();
        ++rose;
    }
    REQUIRE(opponents.statues().count() == 2);
    CHECK(rose == 30); // sixty ticks, two a step
    REQUIRE(opponents.critters().count() == generals + 1);
    const auto risen = standing(CombatantKind::Golem);
    REQUIRE(risen.has_value());
    CHECK(glm::distance(opponents.critters().positionOf(*risen), golem) < 2.0f);
    CHECK(opponents.critters().moveOf(*risen) == "START");
    // The pad at the gargoyle's feet (flagged 0x2002, chained after the pad thirty units
    // south of it) wakes it as a player steps on the first; the eighty-five frames of its
    // ACTIVE sequence later the gargoyle stands.
    players[0].actor.place(gargoyle + Vec3{40.0f, 0.0f, 0.0f});
    step();
    CHECK_FALSE(opponents.statues().woken(*statueNear(gargoyle)));
    players[0].actor.place(Vec3{-83.75f, 0.2578125f, 3.796875f});
    REQUIRE(glm::distance(players[0].actor.position(), gargoyle) > 20.0f);
    const std::array pad{TriggerVisitor{.position = players[0].actor.position(),
                                        .radius = players[0].actor.radius()}};
    world.updateTriggers(1.0f / 30, pad);
    step();
    CHECK(opponents.statues().woken(*statueNear(gargoyle)));
    for (s32 frame = 0; frame < 120 && statueNear(gargoyle).has_value(); ++frame) {
        step();
    }
    REQUIRE(opponents.statues().count() == 1);
    CHECK(opponents.statues().placement(0).enemy.has_value());
    CHECK_FALSE(opponents.statues().woken(0));
    CHECK(standing(CombatantKind::Gargoyle).has_value());
    // A blow wakes one too.
    opponents.close();
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.statues().count() == 3);
    opponents.wakeStatue(*statueNear(gargoyle));
    CHECK(opponents.statues().woken(*statueNear(gargoyle)));
    CHECK_FALSE(opponents.statues().woken(*statueNear(golem)));
    opponents.close();
}

TEST_CASE("a general carries the pickup it stands on and lets it go when slain",
          "[level-opponents][carried][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GENERAL/LEVELG/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G1")));
    world.setPlayerCount(4);
    ItemArchive weapons;
    REQUIRE(weapons.load(root / "WEAPONS"));
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {24.375f, 0.0078125f, 2.5f}, 0);
    // G1 stands a general on a banana (items.c fn_8005D0C4: within two along, three up).
    const Vec3 post{5.6015625f, 9.8984375f, -112.3515625f};
    const PlacedItems& items = world.placedItems();
    std::optional<usize> held;
    for (usize i = 0; i < items.size(); ++i) {
        const Vec3 at = items.item(i).position;
        if (items.item(i).name == "BANANNA" && std::hypot(at.x - post.x, at.z - post.z) < 2.0f) {
            held = i;
        }
    }
    REQUIRE(held.has_value());
    REQUIRE(items.item(*held).visible);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    CHECK(items.item(*held).carried);
    CHECK_FALSE(items.item(*held).visible);
    std::optional<s32> general;
    for (s32 id = 0; id < Critters::kMost; ++id) {
        if (opponents.critters().alive(id) &&
            glm::distance(opponents.critters().positionOf(id), post) < 3.0f) {
            general = id;
        }
    }
    REQUIRE(general.has_value());
    std::vector<s32> helps;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.help = [&](s32 id, usize) {
        helps.push_back(id);
        return true;
    };
    EnemyHit hit;
    hit.player = 0;
    hit.damage = 1000000;
    opponents.critters().hurt(*general, hit);
    opponents.settleRewards(players, host, host);
    CHECK(items.item(*held).carried);
    CHECK_FALSE(items.item(*held).visible);
    bool sawThrow = false;
    bool sawLanding = false;
    Vec3 dropSpot = post;
    f32 highest = post.y;
    for (s32 frame = 0; frame < 180; ++frame) {
        world.update(1.0f / 30);
        effects.update(1.0f / 30);
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
        opponents.settleRewards(players, host, host);
        for (usize i = 0; i < effects.count(); ++i) {
            const auto& effect = effects.effect(i);
            if (effect.name == "BAG_THROW" || effect.name == "BAG_HIT") {
                CHECK_FALSE(items.item(*held).visible);
                CHECK_FALSE(items.item(*held).takeable());
                highest = std::max(highest, effect.position.y);
                dropSpot = effect.position;
                sawThrow |= effect.name == "BAG_THROW";
                sawLanding |= effect.name == "BAG_HIT";
            }
        }
    }
    CHECK(sawThrow);
    CHECK(sawLanding);
    CHECK(highest > post.y + 2);
    CHECK_FALSE(items.item(*held).carried);
    CHECK(items.item(*held).visible);
    CHECK(helps == std::vector<s32>{HelpMessages::kGeneralsCarry});
    CHECK(items.item(*held).takeable());
    CHECK(items.item(*held).position.x == Catch::Approx(dropSpot.x));
    CHECK(items.item(*held).position.z == Catch::Approx(dropSpot.z));
    opponents.close();
}

TEST_CASE("B1 gargoyle wakes on actual player approach before physical contact",
          "[level-opponents][critter-statues][gargoyle-approach][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELB1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GAR_EAGL/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("B1")));
    world.setPlayerCount(1);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{1000}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    std::optional<usize> gargoyle;
    for (usize i = 0; i < opponents.statues().count(); ++i) {
        if (opponents.statues().placement(i).kind == CombatantKind::Gargoyle) {
            gargoyle = i;
            break;
        }
    }
    REQUIRE(gargoyle);
    const auto& placement = opponents.statues().placement(*gargoyle);
    REQUIRE(placement.sight == 20);
    REQUIRE(placement.radius == 8);
    const Vec3 approached = opponents.statues().positionOf(*gargoyle) + Vec3{0, 0, 15};
    REQUIRE_FALSE(opponents.statues().woken(*gargoyle));
    players[0].actor.place(approached);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    CHECK(opponents.statues().woken(*gargoyle));
    CHECK(opponents.statues().rising(*gargoyle));
    CHECK(players[0].actor.position() == approached);
}

TEST_CASE("B1 gargoyle reveals its serpent piece only after its sack lands and opens",
          "[level-opponents][carried][gargoyle-loot][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELB1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("B1")));
    world.setPlayerCount(1);
    ItemArchive weapons;
    REQUIRE(weapons.load(root / "WEAPONS"));
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    const Vec3 post{0.6328125f, 98.4296875f, -11.6640625f};
    const Vec3 start = post + Vec3{0, 0, 8};
    const auto floor = world.collision().floorAt(start, 2, 10);
    REQUIRE(floor.has_value());
    REQUIRE(std::abs(floor->y - post.y) < 2);
    players[0].actor.spawn(0, {}, nullptr, start, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    const auto id = opponents.critters().spawn(CombatantKind::Gargoyle, post, 0.239736f);
    REQUIRE(id.has_value());
    const usize originalCount = world.placedItems().size();
    EnemyHit hit;
    hit.player = 0;
    hit.damage = 1000000;
    opponents.critters().hurt(*id, hit);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    bool thrown = false;
    bool landed = false;
    for (s32 frame = 0; frame < 110; ++frame) {
        world.update(1.0f / 30);
        effects.update(1.0f / 30);
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
        for (usize i = 0; i < effects.count(); ++i) {
            const auto& effect = effects.effect(i);
            if (effect.name == "BAG_THROW" || effect.name == "BAG_HIT") {
                REQUIRE(world.placedItems().size() == originalCount);
                device.draws.clear();
                effects.draw(device, Mat4{1}, {});
                REQUIRE_FALSE(device.draws.empty());
                thrown |= effect.name == "BAG_THROW";
                landed |= effect.name == "BAG_HIT";
            }
        }
    }
    REQUIRE(thrown);
    REQUIRE(landed);
    REQUIRE(world.placedItems().size() == originalCount + 1);
    const auto& reward = world.placedItems().item(originalCount);
    REQUIRE(reward.name == "GARGSERP");
    REQUIRE(reward.takeable());
    const auto landedOn = world.collision().floorAt(reward.position, 2, 10);
    REQUIRE(landedOn.has_value());
    // Set down where the sack ended by AddItemSub (0x80096F54): a tenth over the floor.
    REQUIRE(reward.position.y == Catch::Approx(landedOn->y + PlacedItems::kFloorLift));
    opponents.close();
}

TEST_CASE("Forsaken Province entrance generators breed with the placed enemy roster loaded",
          "[level-opponents][generators][assets]") {
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    Vec3 position{24.375f, 0.0078125f, 2.5f};
    bool inEncounter = false;
    SECTION("entrance replenishes the nearby brood") {}
    SECTION("the native generator encounter reaches and attacks the player") {
        // The playable level-g1-generators scenario, in front of the first
        // authored grunt hut, not the lower entrance on the other side of town.
        position = {100, 10.2f, -72.5f};
        inEncounter = true;
    }
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    test::assetOrSkip("MONSTERS/MAG/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelFixtures fixtures;
    fixtures.bind({device, world, weapons, effects, audio, 1});
    fixtures.setPlayerCount(1);
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, position, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    // All twenty authored swarm placements fit once CAMS' gameplay limit replaces
    // LEVL's initial thirteen. Generators can then use the five remaining slots.
    REQUIRE(world.level()->maxEnemies == 25);
    REQUIRE(opponents.enemies().count() == 20);
    std::array<bool, 3> special{};
    bool skirmishBomber = false;
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        if (!opponents.enemies().alive(id)) {
            continue;
        }
        const s32 variant = opponents.enemies().variantOf(id);
        if (variant >= kArcherStrength && variant <= kSuicideStrength) {
            special[static_cast<usize>(variant - kArcherStrength)] = true;
        }
        skirmishBomber = skirmishBomber || opponents.enemies().algorithmOf(id) == kSkirmishBombWay;
    }
    CHECK(special == std::array<bool, 3>{true, true, true});
    CHECK(skirmishBomber);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    s32 landed = 0;
    events.hurt = [&](usize, f32 damage, HurtKind, bool, const PlayerImpact&) {
        landed += damage > 0 ? 1 : 0;
    };
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    // A camera high over the player: the generators round them are on screen and breed, taking
    // the places of bodies off it.
    ViewVolume overhead;
    overhead.position = players[0].actor.position() + Vec3{0.0f, 80.0f, 0.0f};
    overhead.forward = Vec3{0.0f, -1.0f, 0.0f};
    overhead.up = Vec3{0.0f, 0.0f, 1.0f};
    const auto births = [&] {
        s32 count = 0;
        for (usize g = 0; g < opponents.generators().count(); ++g) {
            count += opponents.generators().bredOf(static_cast<s32>(g));
        }
        return count;
    };
    s32 beforeLosses = 0;
    s32 killed = 0;
    for (s32 frame = 0; frame < 20 * rate; ++frame) {
        opponents.watch(overhead, players[0].actor.position());
        opponents.update(60 / rate, 1.0f / static_cast<f32>(rate), players, fixtures.obstacles(),
                         host, host, host);
        REQUIRE(opponents.enemies().count() <= static_cast<usize>(world.level()->maxEnemies));
        if (frame == 10 * rate) {
            beforeLosses = births();
            // Keep the generators, authored fixtures and placements intact. Defeat
            // only their current offspring and let ordinary quotas/timers refill.
            for (s32 id = 0; id < world.level()->maxEnemies; ++id) {
                if (opponents.enemies().alive(id) && opponents.enemies().generatorOf(id) >= 0) {
                    EnemyHit blow;
                    blow.damage = 10000;
                    opponents.enemies().hurt(id, blow);
                    ++killed;
                }
            }
        }
    }
    s32 bred = 0;
    s32 weakBred = 0;
    for (usize g = 0; g < opponents.generators().count(); ++g) {
        const auto id = static_cast<s32>(g);
        bred += opponents.generators().bredOf(id);
        if (opponents.generators().tierOf(id) == 1) {
            weakBred += opponents.generators().bredOf(id);
        }
    }
    CHECK(bred > 0);
    if (!inEncounter) {
        CHECK(weakBred > 0);
    }
    CHECK(killed > 0);
    CHECK(bred > beforeLosses);
    if (inEncounter) {
        CHECK(landed > 0); // Spawning alone does not prove an encounter reaches the party.
    }
    CHECK(opponents.enemies().count() <= static_cast<usize>(world.level()->maxEnemies));
    opponents.close();
    fixtures.clear();
    effects.clear();
}

TEST_CASE("G1 generators beyond the normal camera attention range do not consume swarm slots",
          "[level-opponents][generators][generator-population][assets]") {
    const auto root = test::assetOrSkip("WDATA/TOWN.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelFixtures fixtures;
    fixtures.bind({device, world, weapons, effects, audio, 1});
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    const Vec3 focus{100, 10.2f, -72.5f};
    players[0].actor.spawn(0, {}, nullptr, focus, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1, true}, players);
    // This camera deliberately includes distant huts in the frustum. do_items
    // additionally clips their attention distance to 50 in the standard camera.
    ViewVolume overhead;
    overhead.position = focus + Vec3{0, 180, 0};
    overhead.forward = {0, -1, 0};
    overhead.up = {0, 0, 1};
    const auto views = LevelOpponents::enemyViews(players);
    auto& generators = opponents.generators();
    auto& enemies = opponents.enemies();
    // Some authored posts deliberately update offscreen; they are not subject
    // to the ordinary generator dispatcher gate.
    std::vector<bool> alwaysActive;
    for (const auto& instance : world.layout().itemInstances()) {
        if (instance.info >= 0 &&
            static_cast<usize>(instance.info) < world.layout().itemInfos().size()) {
            const auto& info = world.layout().itemInfos()[static_cast<usize>(instance.info)];
            if (info.type == ItemInfo::kGenerator) {
                alwaysActive.push_back((info.activeType & 0x40U) != 0 ||
                                       (instance.flags & 1U) != 0);
            }
        }
    }
    // All G1 generator kinds bind in authored order. Use their records, not a
    // position match: floor settling deliberately changes a generator's height.
    REQUIRE(alwaysActive.size() == generators.count());
    for (s32 frame = 0; frame < 180; ++frame) {
        opponents.watch(overhead, focus);
        generators.update(2, enemies, views, fixtures.obstacles());
        auto obstacles = generators.enemyObstacles();
        const auto items = fixtures.obstacles();
        obstacles.insert(obstacles.end(), items.begin(), items.end());
        enemies.update(2, 1.0f / 30, views, obstacles);
    }
    s32 distant = 0;
    s32 nearbyBirths = 0;
    for (s32 g = 0; static_cast<usize>(g) < generators.count(); ++g) {
        if (!generators.standing(g) || generators.algorithmOf(g) == kPatrolWay ||
            alwaysActive[static_cast<usize>(g)]) {
            continue;
        }
        const auto target = generators.target(g, g);
        REQUIRE(target.acquisition);
        const f32 distance = glm::distance(target.acquisition->point, focus);
        CAPTURE(g, distance, generators.bredOf(g));
        if (distance > 50) {
            CHECK(generators.bredOf(g) == 0);
            if (overhead.sees(generators.positionOf(g), 0)) {
                ++distant;
            }
        } else {
            nearbyBirths += generators.bredOf(g);
        }
    }
    CHECK(distant > 0);
    CHECK(nearbyBirths > 0);
    opponents.close();
    fixtures.clear();
}

TEST_CASE("exit settlement credits a last-frame generator kill once without advancing combat",
          "[shop][level-opponents][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(3, {}, nullptr, {0, 0, 0}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    s32 generator = -1;
    for (usize i = 0; i < opponents.generators().count(); ++i) {
        if (opponents.generators().standing(static_cast<s32>(i))) {
            generator = static_cast<s32>(i);
            break;
        }
    }
    REQUIRE(generator >= 0);
    s32 credited = 0;
    // The destroying blow earns five times the bred kind's row (PlayerDamagedItem).
    const s32 worth = generatorExperience(opponents.generators().kindOf(generator), true);
    CHECK(worth > 0);
    s32 destroyed = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.award = [&](s32 player, s32 amount, bool killed) {
        REQUIRE(player == 3);
        REQUIRE(amount == worth);
        REQUIRE_FALSE(killed); // generators are not enemy kills and do not feed turbo
        ++credited;
    };
    events.destroyedGenerator = [&](s32 player) {
        CHECK(player == 3);
        ++destroyed;
    };
    events.levels = [] {};
    opponents.strikeGenerator(generator, 1000000, 3);
    REQUIRE_FALSE(opponents.generators().standing(generator));
    opponents.settleRewards(players, host, host);
    REQUIRE(credited == 1);
    REQUIRE(destroyed == 1);
    opponents.strikeGenerator(generator, 1000000, 3);
    opponents.settleRewards(players, host, host);
    REQUIRE(credited == 1);
    REQUIRE(destroyed == 1);
    opponents.close();
    effects.clear();
}

TEST_CASE("Wraith entrance stops its persistent portal before the emergence effects",
          "[game][screens][level-opponents][wraith][assets]") {
    const auto root = test::assetOrSkip("CRITTER/WRAITH.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/WRAITH/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELJ5/WORLDS.PS2");
    test::assetOrSkip("ITEMS/LEVELJ5/objects.ngc");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("J5");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {0, 0, 0}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.bosses().view().kind == 40);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    u32 portal = 0;
    bool emerged = false;
    bool second = false;
    for (s32 frame = 0; frame < 900 && !second; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
        for (usize i = 0; i < effects.count(); ++i) {
            const auto& effect = effects.effect(i);
            if (effect.name == "INITFX") {
                REQUIRE_FALSE(emerged);
                portal = effect.id;
                REQUIRE(effect.secondsLeft > 1000);
            } else if (effect.name == "GENFX") {
                REQUIRE(portal != 0);
                REQUIRE_FALSE(effects.playing(portal));
                emerged = true;
            } else if (effect.name == "GENFX2") {
                second = true;
            }
        }
        effects.update(1.0f / 30);
    }
    REQUIRE(portal != 0);
    REQUIRE(emerged);
    REQUIRE(second);
    opponents.close();
    REQUIRE(effects.count() == 0);
}

TEST_CASE("Yeti POUND places a single I5 eruption and restores that arena obstacle",
          "[game][screens][level-opponents][yeti][assets]") {
    const auto root = test::assetOrSkip("CRITTER/YETI.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/YETI/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELI5/WORLDS.PS2");
    test::assetOrSkip("ITEMS/LEVELI5/objects.ngc");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("I5");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    SafeRocks rocks;
    REQUIRE(rocks.bind(device, world.layout(), world.items()));
    rocks.setPlayerCount(1);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, rocks.rock(3).position, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.bosses().view().kind == 39);
    REQUIRE(opponents.bosses().raisesArenaRocks());
    rocks.hideForEruptions();
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.arenaTargets = [&rocks] { return rocks.arenaTargets(); };
    usize eruptions = 0;
    events.activateArena = [&](const CombatArenaActivation& activation) {
        REQUIRE(activation.index == 3);
        rocks.scheduleActivation(activation.index, activation.delay);
        ++eruptions;
    };
    for (s32 frame = 0; frame < 3600 && eruptions == 0; ++frame) {
        rocks.update(1.0f / 30.0f);
        opponents.update(2, 1.0f / 30.0f, players, rocks.obstacles(), host, host, host);
        if (eruptions == 0) {
            effects.update(1.0f / 30.0f);
        }
    }
    INFO("Last move: " << opponents.bosses().moveName());
    REQUIRE(eruptions == 1);
    usize visuals = 0;
    for (usize i = 0; i < effects.count(); ++i) {
        const auto& effect = effects.effect(i);
        if (effect.name == "ATTACK12_S0") {
            REQUIRE(effect.attachment.has_value());
            REQUIRE(glm::length(effect.position - rocks.rock(3).position) < 0.001f);
            ++visuals;
        }
    }
    REQUIRE(visuals == 1);
    REQUIRE(rocks.obstacles().empty());
    rocks.update(34.0f / 30.0f);
    REQUIRE_FALSE(rocks.standing(3));
    rocks.update(1.01f / 30.0f);
    REQUIRE(rocks.standing(3));
    REQUIRE(rocks.obstacles().size() == 1);
    REQUIRE(rocks.rock(3).health == 90);
    // Continue the actual fight with the player behind that freshly raised cover.
    // The scene's typed item stops must reach boss shots, not only swarm missiles.
    players[0].actor.spawn(0, {}, nullptr, rocks.rock(3).position + Vec3{0, 0, 10}, 0);
    events.activateArena = [&](const CombatArenaActivation& activation) {
        rocks.scheduleActivation(activation.index, activation.delay);
    };
    usize iceHits = 0;
    for (s32 frame = 0; frame < 1800 && iceHits == 0; ++frame) {
        rocks.update(1.0f / 30.0f);
        std::vector<MissileStop> stops;
        for (usize i = 0; i < rocks.size(); ++i) {
            if (rocks.standing(i)) {
                const auto& rock = rocks.rock(i);
                stops.push_back({.box = rock.obstacle,
                                 .rock = static_cast<s32>(i),
                                 .rockHealth = rock.health,
                                 .rockArmor = rock.armor});
            }
        }
        opponents.update(2, 1.0f / 30.0f, players, rocks.obstacles(), host, host, host, stops);
        for (const RockHit& hit : opponents.takeRockHits()) {
            REQUIRE(rocks.standing(hit.rock));
            const s32 before = rocks.rock(hit.rock).health;
            rocks.strike(hit.rock, hit.damage);
            CHECK(rocks.rock(hit.rock).health < before);
            ++iceHits;
        }
        effects.update(1.0f / 30.0f);
    }
    REQUIRE(iceHits > 0);
    opponents.close();
    CHECK(opponents.takeRockHits().empty());
    for (usize i = 0; i < effects.count(); ++i) {
        INFO("Surviving effect: " << effects.effect(i).name);
        REQUIRE(effects.count() == 0); // effects cannot retain a freed boss archive
    }
}

TEST_CASE("Plague Fiend eruptions are rendered at all three K5 arena anchors",
          "[game][screens][level-opponents][plague][assets]") {
    const auto root = test::assetOrSkip("CRITTER/PBOSS.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/PBOSS/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELK5/WORLDS.PS2");
    test::assetOrSkip("ITEMS/LEVELK5/objects.ngc");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("K5");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    SafeRocks rocks;
    REQUIRE(rocks.bind(device, world.layout(), world.items()));
    rocks.setPlayerCount(1);
    const auto anchors = rocks.attackAnchors();
    REQUIRE(anchors.size() == 3);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 35}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.bosses().view().kind == 38);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.arenaAnchors = [&rocks] { return rocks.attackAnchors(); };
    usize eruptions = 0;
    for (s32 frame = 0; frame < 3600 && eruptions == 0; ++frame) {
        opponents.update(2, 1.0f / 30.0f, players, {}, host, host, host);
        for (usize i = 0; i < effects.count(); ++i) {
            const auto& effect = effects.effect(i);
            if (effect.name == "ATCK10FX") {
                REQUIRE(effect.attachment.has_value());
                REQUIRE(std::ranges::any_of(anchors, [&](const Mat4& anchor) {
                    return glm::length(Vec3{anchor[3]} - effect.position) < 0.001f &&
                           glm::length(Vec3{anchor[2]} - Vec3{effect.transform()[2]}) < 0.001f;
                }));
                ++eruptions;
            }
        }
        effects.update(1.0f / 30.0f);
    }
    INFO("Last move: " << opponents.bosses().moveName());
    REQUIRE(eruptions == 3);
    opponents.close();
    REQUIRE(effects.count() == 0);
}

TEST_CASE("opponent views preserve player identity and hide fallen participants",
          "[game][screens][level-opponents][golem-contact]") {
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(3, {}, nullptr, Vec3{10, 0, 20}, 0);
    players[1].actor.spawn(1, {}, nullptr, Vec3{30, 0, 40}, 0);
    players[1].life = PlayerLife::Dying;
    players[0].actor.save().progress().inventory.addPowerup(9, 4, 0, 30);
    const auto views = LevelOpponents::enemyViews(players);
    REQUIRE(views.size() == 2);
    REQUIRE(views[0].player == 3);
    REQUIRE(views[0].position == players[0].actor.position());
    REQUIRE(views[0].radius == players[0].actor.radius());
    REQUIRE(views[0].collisionRadius == players[0].actor.reach());
    REQUIRE(views[0].collisionHeight ==
            players[0].actor.followPoint().y - players[0].actor.position().y);
    REQUIRE_FALSE(views[0].hidden);
    REQUIRE(views[0].damageable);
    REQUIRE(views[0].invisible);
    REQUIRE(views[1].player == 1);
    REQUIRE(views[1].hidden);
    REQUIRE_FALSE(views[1].damageable);
    players[0].effectGap = 0.25f;
    players[1].breathGap = 0.25f;
    const auto recentViews = LevelOpponents::enemyViews(players);
    CHECK(recentViews[0].recentlyHit);
    CHECK(recentViews[1].recentlyHit);
    players[1].life = PlayerLife::Standing;
    ComboMove::link(players[0].combo, 0, players[1].combo, 1, 0);
    const auto protectedViews = LevelOpponents::enemyViews(players);
    for (const auto& view : protectedViews) {
        CHECK_FALSE(view.hidden); // immunity is not invisibility or untargetability
        CHECK_FALSE(view.damageable);
        CHECK_FALSE(view.comboRiding);
    }
    // Only the body hung on the other's node rides (hud_flags 0x20): the partner a warrior
    // lifts, and a valkyrie on the partner it took hold of, who carries it.
    ComboMove::advance(players[0].combo, players[1].combo, {.act1 = true}, 1);
    REQUIRE(players[1].combo.riding);
    const auto liftedViews = LevelOpponents::enemyViews(players);
    CHECK_FALSE(liftedViews[0].comboRiding);
    CHECK(liftedViews[1].comboRiding);
    ComboMove::link(players[0].combo, 0, players[1].combo, 1, ComboMove::kValkyrie);
    ComboMove::advance(players[0].combo, players[1].combo, {.act1 = true}, 1);
    REQUIRE(players[0].combo.riding);
    const auto carriedViews = LevelOpponents::enemyViews(players);
    CHECK(carriedViews[0].comboRiding);
    CHECK_FALSE(carriedViews[1].comboRiding);
}

TEST_CASE("opponent phases interleave legend victory and progression in order",
          "[game][screens][level-opponents]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    const auto root = test::scratchDirectory("level-opponents-empty");
    std::vector<std::string> phases;
    const test::OpponentScript events{
        .hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) { FAIL("No combatants"); },
        .settleBlasts = [&] { phases.emplace_back("blast"); },
        .legend = [](const LegendEvent&) { FAIL("No boss"); },
        .advanceLegend =
            [&](f32 seconds) {
                REQUIRE(seconds == 0.1f);
                phases.emplace_back("legend");
            },
        .fallen = [](const Vec3&) { FAIL("No boss"); },
        .spew = [](const CombatSpew&) { FAIL("No boss"); },
        .advanceVictory =
            [&](s32 ticks, f32 seconds) {
                REQUIRE(ticks == 6);
                REQUIRE(seconds == 0.1f);
                phases.emplace_back("victory");
            },
        .levels = [&] { phases.emplace_back("levels"); },
        .award = [](s32, s32, bool) { FAIL("No kills"); },
        .destroyedGenerator = [](s32) { FAIL("No generators"); },
        .blocksBreath = {},
        .blocksArea = {},
        .arenaAnchors =
            [&] {
                phases.emplace_back("arenaAnchors");
                return std::vector<Mat4>{};
            },
        .arenaTargets =
            [&] {
                phases.emplace_back("arenaTargets");
                return std::vector<CombatArenaTarget>{};
            },
        .activateArena = {},
        .shake = {},
        .help = {},
        .blastScenery = {}};
    test::ScriptedOpponents host{events};
    opponents.update(6, 0.1f, {}, {}, host, host, host);
    REQUIRE(phases.empty());
    opponents.open({device, world, weapons, effects, audio, root, 1}, {});
    opponents.update(6, 0.1f, {}, {}, host, host, host);
    REQUIRE(phases == std::vector<std::string>{"blast", "arenaAnchors", "arenaTargets", "legend",
                                               "victory", "levels"});
    opponents.close();
    opponents.close();
    opponents.update(6, 0.1f, {}, {}, host, host, host);
    REQUIRE(phases.size() == 6);
    REQUIRE_FALSE(opponents.bosses().present());
    REQUIRE_FALSE(opponents.meter().bound());
}

/** Opponent events that note each hook as a tick calls it, and keep every tick's hooks,
 * joined, in the order a tick first showed them. */
struct HookOrder {
    std::vector<std::string> tick;   ///< the hooks of the tick under way, as they come
    std::vector<std::string> orders; ///< each order a tick showed, first shown first
    test::OpponentScript events{
        .hurt = [this](usize, f32, HurtKind, bool, const PlayerImpact&) { note("hurt"); },
        .settleBlasts = [] {},
        .legend = [this](const LegendEvent&) { note("legend"); },
        .advanceLegend = [this](f32) { note("advanceLegend"); },
        .fallen = [this](const Vec3&) { note("fallen"); },
        .spew = [this](const CombatSpew&) { note("spew"); },
        .advanceVictory = [this](s32, f32) { note("advanceVictory"); },
        .levels = [this] { note("levels"); },
        .award = [this](s32, s32, bool) { note("award"); },
        .destroyedGenerator = [this](s32) { note("destroyedGenerator"); },
        .blocksBreath = {},
        .blocksArea = {},
        .arenaAnchors = {},
        .arenaTargets = {},
        .activateArena = [this](const CombatArenaActivation&) { note("activateArena"); },
        .shake = [this] { note("shake"); },
        .help =
            [this](s32, usize) {
                note("help");
                return true;
            },
        .blastScenery = {}};
    test::ScriptedOpponents host{events};

    HookOrder() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(HookOrder);
    ~HookOrder() = default;
    void note(std::string_view hook) { tick.emplace_back(hook); }
    /** Ends the tick under way, keeping its order unless a tick before showed it. */
    void endTick() {
        std::string order;
        for (const std::string& hook : tick) {
            order += order.empty() ? hook : " " + hook;
        }
        if (std::ranges::find(orders, order) == orders.end()) {
            orders.push_back(order);
        }
        tick.clear();
    }
};

/** A general of its own making, in the costume of `realm`, whose blow lands on what stands
 * within ten of it, shaking the camera as it does; the root it is written under. */
std::filesystem::path writeShakingGeneral(char realm) {
    const auto root = test::scratchDirectory("level-opponents-shaking-general");
    const auto archive = root / "MONSTERS/GENERAL" / std::format("LEVEL{}", realm);
    std::filesystem::create_directories(root / "critter");
    std::filesystem::create_directories(archive / "models");
    std::filesystem::create_directories(archive / "textures");
    writeTextFile(archive / "models/body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"models/body.obj","meshTriangles":1}]})");
    writeFile(archive / "textures/skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
      {"index":0,"name":"SKIN","file":"textures/skin.png","width":2,"height":2,"flags":0}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"BODY",
      "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
      "sequences":[{"name":"STEP","frames":3}]},
      {"name":"IMPACT","nodes":[],"sequences":[{"name":"PLAY","frames":30,"rate":30}]}]})");
    writeTextFile(root / "critter/GENERAL.json",
                  std::format(R"({{
      "descriptors":[{{"prefix":"BODY","name":"GENERAL","type":{}}}],
      "types":[{{"moveCount":3,"maxHealth":100,"radius":1,"expValue":50}}],
      "moves":[{{"name":"READY","anim":"STEP","type":32,"interrupt":60}},
        {{"name":"ATTACK","anim":"STEP","type":128,"priority":20,"target":{{"maxDistance":5}},
          "frameStart":0,"frameEnd":2,"damage0":0}},
        {{"name":"DEATH","anim":"STEP","type":17,"priority":999}}],
      "damages":[{{"type":0,"maxDistance":10,"damage":10,"sfxIndex":0}}],
      "sounds":[{{"name":"IMPACT","flags":{}}}]}})",
                              static_cast<s32>(CombatantKind::General), effect_flags::kShakes));
    return root;
}

TEST_CASE("a great one's hooks keep their phase order", "[level-opponents]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    const auto root = writeShakingGeneral(world.ref().name.front());
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 3}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.critters().spawnGeneral(Vec3{0}, 0) == 0);
    HookOrder hooks;
    const auto advance = [&] {
        opponents.update(2, 1.0f / 30, players, {}, hooks.host, hooks.host, hooks.host);
        effects.update(1.0f / 30);
        hooks.endTick();
    };
    // It strikes the party, the camera shaking.
    for (s32 frame = 0; frame < 60; ++frame) {
        advance();
    }
    // The party's blow on it is worth its share.
    EnemyHit blow;
    blow.damage = 5;
    blow.player = 0;
    opponents.critters().hurt(0, blow);
    advance();
    // A great one's shake and blow come after the victory, its worth before the levels.
    CHECK(hooks.orders ==
          std::vector<std::string>{"advanceLegend advanceVictory shake hurt levels",
                                   "advanceLegend advanceVictory levels",
                                   "advanceLegend advanceVictory shake levels",
                                   "advanceLegend advanceVictory shake award levels"});
    opponents.close();
    effects.clear();
}

TEST_CASE("a boss level's hooks keep their phase order", "[level-opponents][assets]") {
    const auto root = test::assetOrSkip("CRITTER/LICH.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G5");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    CharacterSave save;
    REQUIRE(save.progress().relics.addLegend(legendRealmOf(41)));
    players[0].actor.spawn(0, save, nullptr, Vec3{0}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.bosses().view().kind == 41);
    HookOrder hooks;
    opponents.bosses().wake();
    // Where the party stands from him, kept there every tick.
    Vec3 away{0, 0, 12};
    const auto advance = [&] {
        if (const Vec3* boss = opponents.bosses().position()) {
            players[0].actor.place(*boss + away);
        }
        opponents.update(2, 1.0f / 30, players, {}, hooks.host, hooks.host, hooks.host);
        effects.update(1.0f / 30);
        hooks.endTick();
    };
    // The rite runs its course and the fight goes on a while.
    for (s32 frame = 0; frame < 900; ++frame) {
        advance();
    }
    // A blow of the party's on him.
    EnemyHit blow;
    blow.damage = 1;
    blow.player = 0;
    opponents.bosses().hurt(blow);
    advance();
    // Hurt below half, he spits generators; the party's blow on one destroys it.
    blow.damage = opponents.bosses().view().maxHealth * 0.6f;
    opponents.bosses().hurt(blow);
    away = Vec3{0, 0, 20};
    s32 generator = -1;
    for (s32 frame = 0; frame < 9000 && generator < 0; ++frame) {
        advance();
        generator = firstStandingGenerator(opponents.generators());
    }
    REQUIRE(generator >= 0);
    opponents.strikeGenerator(generator, 1000, 0, players);
    advance();
    // A blow that fells him.
    blow.damage = opponents.bosses().view().maxHealth * 10;
    opponents.bosses().hurt(blow);
    for (s32 frame = 0; frame < 900; ++frame) {
        advance();
    }
    // The shots' harm comes before the rite, his blows' after it; his coins, his fall and
    // his worth before the victory; the levels, then the generators' worth, last.
    CHECK(hooks.orders ==
          std::vector<std::string>{"advanceLegend advanceVictory levels",
                                   "legend advanceLegend advanceVictory levels",
                                   "legend advanceLegend award advanceVictory levels",
                                   "hurt advanceLegend advanceVictory levels",
                                   "hurt hurt advanceLegend advanceVictory levels",
                                   "hurt advanceLegend hurt advanceVictory levels",
                                   "advanceLegend hurt advanceVictory levels",
                                   "advanceLegend award advanceVictory levels",
                                   "advanceLegend advanceVictory levels award destroyedGenerator",
                                   "advanceLegend award award advanceVictory levels",
                                   "advanceLegend spew advanceVictory levels",
                                   "advanceLegend fallen advanceVictory levels"});
    opponents.close();
    effects.clear();
}

TEST_CASE("area immunity counts down independently for each player's runtime",
          "[game][screens][level-opponents][boss-areas]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    const auto root = test::scratchDirectory("area-immunity");
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(3, {}, nullptr, {}, 0);
    players[1].actor.spawn(1, {}, nullptr, {}, 0);
    players[0].effectGap = 0.25f;
    players[1].effectGap = 0.05f;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.update(6, 0.1f, players, {}, host, host, host);
    REQUIRE(players[0].effectGap > 0.14f);
    REQUIRE(players[0].effectGap < 0.16f);
    REQUIRE(players[1].effectGap == 0);
    opponents.update(12, 0.2f, players, {}, host, host, host);
    REQUIRE(players[0].effectGap == 0);
}

TEST_CASE("area contacts share effect immunity but not the breath timer",
          "[game][screens][level-opponents][boss-areas]") {
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(3, {}, nullptr, Vec3{0, 0, 12}, 0);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    s32 contacts = 0;
    events.hurt = [&](usize index, f32 amount, HurtKind kind, bool directed, const PlayerImpact&) {
        REQUIRE(index == 0);
        REQUIRE(amount == 50);
        REQUIRE(kind == HurtKind::Blow);
        REQUIRE(directed);
        ++contacts;
    };
    CombatBlow blow;
    blow.player = 3;
    blow.damage = 50;
    blow.area = true;
    blow.repeatGap = 0.25f;
    bool blocked = true;
    events.blocksArea = [&](const Vec3&, const Vec3&) { return blocked; };
    LevelOpponents::applyCritterBlow(blow, players, host, host);
    REQUIRE(contacts == 0);
    REQUIRE(players[0].effectGap == 0);
    blocked = false;
    LevelOpponents::applyCritterBlow(blow, players, host, host);
    REQUIRE(contacts == 1);
    REQUIRE(players[0].effectGap == 0.25f);
    REQUIRE(players[0].breathGap == 0);
    blow.critter = 7;
    LevelOpponents::applyCritterBlow(blow, players, host, host);
    REQUIRE(contacts == 1);
    players[0].effectGap = 0;
    players[0].breathGap = 1;
    blocked = true;
    blow.origin.z = 3; // contacts within ten units do not consult cover
    LevelOpponents::applyCritterBlow(blow, players, host, host);
    REQUIRE(contacts == 2);
    players[0].effectGap = 0;
    players[0].life = PlayerLife::Dying;
    LevelOpponents::applyCritterBlow(blow, players, host, host);
    REQUIRE(contacts == 2);
}

TEST_CASE("a great one's blows land every quarter second through the shared hit gap",
          "[game][screens][level-opponents][breath]") {
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(3, {}, nullptr, {}, 0);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    s32 contacts = 0;
    events.hurt = [&](usize, f32, HurtKind kind, bool, const PlayerImpact&) {
        REQUIRE(kind == HurtKind::Blow);
        ++contacts;
    };
    CombatBlow blow;
    blow.player = 3;
    blow.damage = 10;
    blow.gated = true;
    CHECK(LevelOpponents::applyCritterBlow(blow, players, host, host));
    REQUIRE(contacts == 1);
    REQUIRE(players[0].breathGap == 0.25f); // fxhittime, as breath has it
    CHECK_FALSE(LevelOpponents::applyCritterBlow(blow, players, host, host));
    REQUIRE(contacts == 1);
    players[0].breathGap = 0;
    LevelOpponents::applyCritterBlow(blow, players, host, host);
    REQUIRE(contacts == 2);
    // An ungated contact (a ring, once a move) is not held off.
    blow.gated = false;
    LevelOpponents::applyCritterBlow(blow, players, host, host);
    REQUIRE(contacts == 3);
}

TEST_CASE("the Lich's spear poke, axe sweep and chain spin test their blow once a swing, so each "
          "lands at most once",
          "[game][level-opponents][lich][blow-cadence][assets]") {
    const auto root = test::assetOrSkip("CRITTER/LICH.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    const std::string name = GENERATE("POKE_L", "AXEF_L", "CHAIN");
    CAPTURE(name);
    test::FakeRenderDevice device;
    test::CombatantFixture fixture;
    fixture.open(device, root, nullptr, {}, 'G');
    REQUIRE(fixture.spawn("LICH", {}, 0));
    const CritterData& data = *fixture.actor.data();
    const auto index = data.moveNamed(name);
    REQUIRE(index);
    const MoveDefinition& move = data.moves()[*index];
    // A sidestep's blow, or a stomp's in its second slot, which CritterCopyAnim's default case
    // raises once a move.
    REQUIRE((move.type == MoveDefinition::kStepLeft || move.type == MoveDefinition::kStompMove));
    const AttackDefinition* first = data.damage(move.damage0);
    const AttackDefinition* harm = first != nullptr && first->type == AttackDefinition::kBlow
                                       ? first
                                       : data.damage(move.damage1);
    REQUIRE(harm);
    REQUIRE(harm->type == AttackDefinition::kBlow);
    REQUIRE(harm->damage > 0);
    REQUIRE(fixture.actor.setMove(*index, {.frame = 0, .target = 0, .yaw = std::nullopt}));

    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, fixture.actor.position(), 0);
    // A player standing so wide about the Lich that the weapon's reach takes it in the whole
    // swing long, held off only by its hit gap.
    std::array<EnemyView, 1> views;
    views[0].player = 0;
    views[0].radius = 60;
    views[0].height = 160;
    s32 hits = 0;
    test::OpponentScript events;
    events.hurt = [&](usize, f32, HurtKind, bool, const PlayerImpact&) { ++hits; };
    test::ScriptedOpponents host{events};
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents level;
    level.open(
        {device, world, weapons, effects, audio, test::scratchDirectory("lich-blow-cadence"), 1},
        {});
    constexpr f32 kTick = 1.0f / 60;
    s32 lastFrame = -1;
    for (s32 update = 0; update < 1200; ++update) {
        level.update(1, kTick, players, {}, host, host, host); // runs the hit gap down
        views[0].position = fixture.actor.position() - Vec3{0, 40, 0};
        fixture.update(1, kTick, views);
        if (fixture.actor.moveName() != name) {
            break; // what this update struck, the next move struck
        }
        lastFrame = static_cast<s32>(fixture.actor.animation().frame());
        for (const CombatBlow& blow : fixture.actor.takeBlows()) {
            if (!blow.area) { // the chain spin's ring is an area of its own
                LevelOpponents::applyCritterBlow(blow, players, host, host);
            }
        }
        fixture.actor.takeCues();
        fixture.actor.takeShots();
    }
    level.close();
    // The swing played its whole window, in which the gap alone would let it land again.
    CAPTURE(lastFrame);
    REQUIRE(lastFrame >= move.frameEnd);
    CHECK(hits == 1);
}

TEST_CASE("breath contacts share a player's quarter-second gate across creatures",
          "[game][screens][level-opponents][breath]") {
    std::array<PlayerRuntime, 3> players;
    players[0].actor.spawn(3, {}, nullptr, {}, 0);
    players[1].actor.spawn(1, {}, nullptr, {}, 0);
    players[2].actor.spawn(2, {}, nullptr, {}, 0);
    players[2].life = PlayerLife::Dying;
    std::vector<usize> hurt;
    std::vector<HurtKind> kinds;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [&](usize index, f32 damage, HurtKind kind, bool directed,
                      const PlayerImpact& impact) {
        REQUIRE(damage == 40);
        REQUIRE(directed);
        REQUIRE(impact.flags == damage::kKnockDown);
        REQUIRE(impact.direction == Vec3(0, 0, -1));
        hurt.push_back(index);
        kinds.push_back(kind);
    };
    CombatBlow fire;
    fire.player = 3;
    fire.damage = 40;
    fire.flags = damage::kKnockDown;
    fire.direction = {0, 0, -1};
    fire.breath = true;
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hurt == std::vector<usize>{0});
    REQUIRE(kinds.back() == HurtKind::Burn);
    REQUIRE(players[0].breathGap == 0.25f);
    fire.critter = 7;
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hurt.size() == 1);
    fire.player = 1;
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hurt == std::vector<usize>{0, 1});
    fire.player = 2;
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hurt.size() == 2);
    fire.player = 3;
    fire.breath = false;
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hurt.size() == 3);
    REQUIRE(kinds.back() == HurtKind::Blow);
    REQUIRE(players[0].breathGap == 0.25f);

    // Run the real level phase to expire the gate, without any assets/combatants.
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    opponents.open(
        {device, world, weapons, effects, audio, test::scratchDirectory("breath-contact-level"), 1},
        {});
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    opponents.update(14, 0.24f, players, {}, host, host, host);
    fire.breath = true;
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hurt.size() == 3);
    opponents.update(1, 0.011f, players, {}, host, host, host);
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hurt.size() == 4);
    REQUIRE(players[0].breathGap == 0.25f);
}

TEST_CASE("breath blocked by arena cover neither damages nor consumes the breath timer",
          "[game][screens][level-opponents][breath]") {
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 20}, 0);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    s32 hits = 0;
    events.hurt = [&](usize, f32, HurtKind, bool, const PlayerImpact&) { ++hits; };
    bool blocked = true;
    events.blocksBreath = [&](const Vec3& from, const Vec3& to) {
        REQUIRE(from == Vec3{0, 7, 0});
        REQUIRE(to.z == 20);
        return blocked;
    };
    CombatBlow fire;
    fire.player = 0;
    fire.damage = 40;
    fire.breath = true;
    fire.origin = Vec3{0, 7, 0};
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hits == 0);
    REQUIRE(players[0].breathGap == 0);
    blocked = false;
    LevelOpponents::applyCritterBlow(fire, players, host, host);
    REQUIRE(hits == 1);
    REQUIRE(players[0].breathGap == 0.25f);
}

TEST_CASE("a grab's release holds the thrown player off breaths and gated blows",
          "[game][screens][level-opponents][combatant-grab][hit-gap]") {
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(3, {}, nullptr, {}, 0);
    players[1].actor.spawn(1, {}, nullptr, {}, 0);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    s32 hits = 0;
    events.hurt = [&](usize, f32, HurtKind, bool, const PlayerImpact&) { ++hits; };
    CombatGrab hold;
    hold.player = 3;
    hold.critter = 4000;
    hold.attachment = glm::translate(Mat4{1}, Vec3{0, 5, 0});
    LevelOpponents::applyGrab(hold, true, players);
    REQUIRE(players[0].capture.held());
    CombatBlow blow;
    blow.player = 3;
    blow.damage = 10;
    blow.gated = true;
    SECTION("thrown, it is left alone for the release's gap") {
        CombatGrab release;
        release.player = 3;
        release.critter = 4000;
        release.velocity = {0, -100, 995};
        release.damage = 100;
        release.breathGap = 0.1f;
        // A release for a player nobody holds strikes nobody.
        CombatGrab stray = release;
        stray.player = 1;
        LevelOpponents::applyGrab(stray, true, players);
        CHECK(players[1].breathGap == 0);
        LevelOpponents::applyGrab(release, true, players);
        CHECK(players[0].capture.flying());
        CHECK(players[0].breathGap == Catch::Approx(0.1f));
        CHECK_FALSE(LevelOpponents::applyCritterBlow(blow, players, host, host));
        blow.gated = false;
        blow.breath = true;
        CHECK_FALSE(LevelOpponents::applyCritterBlow(blow, players, host, host));
        CHECK(hits == 0);
    }
    SECTION("a cancelled hold strikes nobody") {
        CombatGrab cancel;
        cancel.player = 3;
        cancel.critter = 4000;
        LevelOpponents::applyGrab(cancel, true, players);
        CHECK_FALSE(players[0].capture.held());
        CHECK(players[0].breathGap == 0);
        CHECK(LevelOpponents::applyCritterBlow(blow, players, host, host));
        CHECK(hits == 1);
    }
}

TEST_CASE("the level keeps boss effects on their animated node or full model root",
          "[game][screens][level-opponents][breath][boss-effects][stop-time][assets]") {
    const auto root = test::assetOrSkip("CRITTER/DRAGON.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/DRAGON/ANIM.PS2");
    s32 kind = 34;
    f32 distance = 25;
    bool rootEffect = false;
    bool timeStopped = false;
    CritterData lichData;
    SECTION("Dragon FIRE rides its animated mouth") {}
    SECTION("Stop Time does not prevent the Dragon from attacking") {
        timeStopped = true;
    }
    SECTION("Lich attack wind-up rides its elevated root") {
        test::assetOrSkip("CRITTER/LICH.WAD");
        test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
        kind = 41;
        distance = 6;
        rootEffect = true;
        REQUIRE(lichData.load(root / "CRITTER/LICH.WAD"));
    }
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, distance}, 0);
    if (timeStopped) {
        players[0].actor.save().progress().inventory.addPowerup(powerup::kSpecial,
                                                                powerup::kStopTime, 0, 60);
    }
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.bosses().spawn(kind, Vec3{0}, 0));
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    u32 effectId = 0;
    s32 attachedFrames = 0;
    for (s32 tick = 0; tick < 2400 && attachedFrames < 20; ++tick) {
        opponents.update(1, 1.0f / 60, players, {}, host, host, host);
        for (usize e = 0; e < effects.count(); ++e) {
            const auto& effect = effects.effect(e);
            const bool rootAttack = effect.name.starts_with("ATK") &&
                                    std::ranges::any_of(lichData.sounds(), [&](const auto& sound) {
                                        return sound.tree == effect.name && (sound.flags & 1U) != 0;
                                    });
            if (rootEffect ? !rootAttack : effect.name != "FIRE") {
                continue;
            }
            effectId = effect.id;
            REQUIRE(effect.attachment.has_value());
            const auto parent = rootEffect ? opponents.bosses().rootTransform()
                                           : opponents.bosses().nodeTransform("NODE#01");
            REQUIRE(parent.has_value());
            CAPTURE(effect.name, effect.position.x, effect.position.y, effect.position.z,
                    (*parent)[3].x, (*parent)[3].y, (*parent)[3].z, effect.scale);
            REQUIRE(effect.transform() == *parent);
            if (!rootEffect) {
                REQUIRE(effect.particles.field().size() == 2);
            }
            ++attachedFrames;
        }
        effects.update(1.0f / 60);
    }
    REQUIRE(attachedFrames == 20);
    REQUIRE(effects.playing(effectId));
    opponents.close();
    REQUIRE_FALSE(effects.playing(effectId));
}
TEST_CASE("boss relics choose the first eligible controller rather than party storage order",
          "[level-opponents][boss-relics][multiplayer][assets]") {
    // gauntworld.c's level initialization scans controller slots 0..3 and accepts
    // playing/arriving players (states 1/5/3), never dying or waiting-in-tower slots.
    const auto root = test::assetOrSkip("CRITTER/LICH.WAD").parent_path().parent_path();
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G5");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 2> players;
    CharacterSave save;
    const s32 realm = legendRealmOf(41);
    REQUIRE(save.progress().relics.addLegend(realm));
    players[0].actor.spawn(3, save, nullptr, Vec3{0}, 0);
    players[1].actor.spawn(1, save, nullptr, Vec3{0}, 0);
    s32 bearer = 3;
    SECTION("both living holders use controller order") {
        bearer = 1;
    }
    SECTION("a dying holder cannot brandish the relic") {
        players[1].life = PlayerLife::Dying;
    }
    SECTION("a holder waiting in the tower cannot brandish the relic") {
        players[1].life = PlayerLife::InTower;
    }
    SECTION("a fallen first stored holder cannot mask a later living holder") {
        players[0].life = PlayerLife::InTower;
        bearer = 1;
    }
    SECTION("a departed holder is not a participant") {
        players[1].departed = true;
    }
    SECTION("an earlier living controller without the relic is skipped") {
        REQUIRE(players[1].actor.save().progress().relics.spendLegend(realm));
    }
    SECTION("no eligible holder leaves the boss rite inactive") {
        players[0].life = PlayerLife::InTower;
        players[1].life = PlayerLife::Dying;
        bearer = -1;
    }
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.bosses().view().kind == 41);
    CHECK(opponents.bosses().legend().player() == bearer);
    CHECK(opponents.bosses().legend().stage() ==
          (bearer < 0 ? LegendRite::Stage::None : LegendRite::Stage::Carried));
    // Selecting a bearer does not consume anyone's inventory before the rite starts.
    CHECK(players[0].actor.save().progress().relics.hasLegend(realm));
    opponents.close();
}

TEST_CASE("on a native level a brandished legend spends the bearer's relic once before the "
          "encounter hears of it",
          "[level-opponents][boss-relics][assets]") {
    const auto root = test::assetOrSkip("CRITTER/LICH.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G5");
    REQUIRE(level.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    const s32 realm = legendRealmOf(41);
    const s32 other = legendRealmOf(34);
    CharacterSave save;
    REQUIRE(save.progress().relics.addLegend(realm));
    REQUIRE(save.progress().relics.addLegend(other));
    const Relics held = save.progress().relics;
    Relics spent = held;
    REQUIRE(spent.spendLegend(realm));
    // The bearer is the first controller, stored second.
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(1, save, nullptr, Vec3{0}, 0);
    players[1].actor.spawn(0, save, nullptr, Vec3{0}, 0);
    const auto relicsOf = [&](usize member) -> const Relics& {
        return players[member].actor.save().progress().relics;
    };
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.bosses().view().kind == 41);
    REQUIRE(opponents.bosses().legend().player() == 0);
    REQUIRE(opponents.bosses().position() != nullptr);
    for (PlayerRuntime& player : players) {
        player.actor.place(*opponents.bosses().position() + Vec3{0, 0, 10});
    }
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    usize brandished = 0;
    events.legend = [&](const LegendEvent& event) {
        if (event.cue != LegendCue::Brandished) {
            return;
        }
        ++brandished;
        CHECK(event.player == 0);
        CHECK(event.realm == realm);
        CHECK(relicsOf(1) == spent);
        CHECK(relicsOf(0) == held);
    };
    constexpr s32 kMostUpdates = 3000;
    for (s32 i = 0; i < kMostUpdates && !opponents.bosses().legend().thrown(); ++i) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE(opponents.bosses().legend().thrown());
    CHECK(brandished == 1);
    CHECK(relicsOf(1) == spent);
    CHECK(relicsOf(0) == held);
    opponents.close();
}

TEST_CASE("the Lich's emergence cue hides the arena mound when he wakes",
          "[game][screens][level-opponents][boss-effects][assets]") {
    const auto root = test::assetOrSkip("CRITTER/LICH.WAD").parent_path().parent_path();
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::assetOrSkip("WDATA/TOWN.WAD");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G5");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    const auto& objects = world.layout().objects();
    const auto mound = std::ranges::find(objects, "G5BIGDIRT", &WorldObject::name);
    REQUIRE(mound != objects.end());
    const auto index = static_cast<usize>(std::distance(objects.begin(), mound));
    REQUIRE_FALSE(world.scene().moving(index));
    REQUIRE(world.scene().objectVisible(index));
    const usize triangles = world.collision().triangleCount();
    const Mat4 transform = world.scene().worldTransform(index);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    opponents.open({device, world, weapons, effects, audio, root, 1}, {});
    REQUIRE(opponents.bosses().view().kind == 41);
    REQUIRE(opponents.bosses().position() != nullptr);
    players[0].actor.spawn(0, {}, nullptr, *opponents.bosses().position() + Vec3{0, 0, 10}, 0);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    opponents.update(2, 1.0f / 30, {}, {}, host, host, host);
    REQUIRE(world.scene().objectVisible(index)); // asleep: no callback yet
    // Two seconds pass before he may wake, however near the party stands (CritterBossAI).
    for (s32 i = 0; i < 58; ++i) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE(world.scene().objectVisible(index));
    for (s32 i = 0; i < 3; ++i) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE_FALSE(world.scene().objectVisible(index));
    REQUIRE(world.scene().worldTransform(index) == transform);
    REQUIRE(world.collision().triangleCount() == triangles);
    REQUIRE(world.objectAlpha(index) == 1);
    bool gravel = false;
    for (usize i = 0; i < effects.count(); ++i) {
        gravel |= effects.effect(i).name == "GENFX";
    }
    REQUIRE(gravel);
    REQUIRE_FALSE(world.setObjectVisible("MISSING", false));
    opponents.close();
    effects.clear();
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.scene().objectVisible(index));
}
TEST_CASE("Stop Time prevents melee releases without stopping incoming damage or death",
          "[level-opponents][stop-time]") {
    const auto root = test::scratchDirectory("opponents-stop-time");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(2, {}, nullptr, Vec3{0, 0, 2}, 0);
    auto& inventory = players[0].actor.save().progress().inventory;
    inventory.addPowerup(powerup::kSpecial, powerup::kStopTime, 0, 60);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn(EnemySpawn{.kind = kGruntKind, .tier = 1, .placed = true}, {});
    REQUIRE(id);
    usize contacts = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [&](usize, f32, HurtKind, bool, const PlayerImpact&) { ++contacts; };
    const auto tick = [&] { opponents.update(2, 1.0f / 30, players, {}, host, host, host); };
    for (s32 frame = 0; frame < 90; ++frame) {
        tick();
    }
    CHECK(contacts == 0);
    CHECK(enemies.animatorOf(*id)->player().frame() == 0);
    inventory.powerups[0].on = false;
    for (s32 frame = 0; frame < 90 && contacts == 0; ++frame) {
        tick();
    }
    REQUIRE(contacts > 0);
    inventory.powerups[0].on = true;
    const usize before = contacts;
    const f32 heldFrame = enemies.animatorOf(*id)->player().frame();
    for (s32 frame = 0; frame < 90; ++frame) {
        tick();
    }
    CHECK(contacts == before);
    CHECK(enemies.animatorOf(*id)->player().frame() == heldFrame);
    opponents.strikeEnemy(*id, 1000, 0, Vec3{0, 0, 1}, -1, players);
    for (s32 frame = 0; frame < 120; ++frame) {
        tick();
    }
    CHECK(enemies.count() == 0);
    CHECK(contacts == before);
    opponents.close();
}

TEST_CASE("IT's touch makes its player it, taking it from whoever was, and says so",
          "[level-opponents][it]") {
    const auto root = test::scratchDirectory("opponents-it");
    writeMeleeEnemy(root, kItKind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, -80}, 0);
    players[1].actor.spawn(2, {}, nullptr, Vec3{0, 0, 2}, 0); // against IT
    players[0].itTicks = 50;
    const auto views = LevelOpponents::enemyViews(players);
    CHECK(views[0].it);
    CHECK_FALSE(views[1].it);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kItKind));
    REQUIRE(enemies.spawn(EnemySpawn{.kind = kItKind, .tier = 1, .placed = true}, {}));
    std::vector<std::pair<s32, usize>> helps;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) { FAIL("IT is worth nothing"); };
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) { FAIL("IT never strikes"); };
    events.help = [&](s32 id, usize index) {
        helps.emplace_back(id, index);
        return true;
    };
    for (s32 frame = 0; frame < 300 && helps.empty(); ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    CHECK(helps == std::vector<std::pair<s32, usize>>{{HelpMessages::kNowIt, 1}});
    CHECK(players[0].itTicks == 0);
    CHECK(players[1].itTicks == 1);
    opponents.close();
}

TEST_CASE("the swarm is heard at full within twenty of the nearest player, gone past seventy",
          "[game][screens][level-opponents][enemy-sound]") {
    const std::array hearers{Vec3{0, 0, 0}, Vec3{100, 0, 0}};
    CHECK(LevelOpponents::attenuation(Vec3{10, 0, 0}, hearers) == 1.0f);
    CHECK(LevelOpponents::attenuation(Vec3{0, 0, 20}, hearers) == Catch::Approx(1.0f));
    CHECK(LevelOpponents::attenuation(Vec3{0, 0, 45}, hearers) == Catch::Approx(0.5f));
    CHECK(LevelOpponents::attenuation(Vec3{0, 0, 70}, hearers) ==
          Catch::Approx(0.0f).margin(1e-6f));
    CHECK(LevelOpponents::attenuation(Vec3{95, 0, 0}, hearers) == 1.0f); // the nearer one
    CHECK(LevelOpponents::attenuation(Vec3{0, 0, 500}, {}) == 1.0f);     // nobody standing
}

TEST_CASE("a character hits a generator a hundredth softer a level under the place, a tenth "
          "harder a level over",
          "[level-opponents][generators]") {
    CHECK(LevelOpponents::generatorPowerScale(5, 0.0f) == 1.0f); // no level for the place
    CHECK(LevelOpponents::generatorPowerScale(5, 5.0f) == 1.0f);
    CHECK(LevelOpponents::generatorPowerScale(1, 11.0f) == Catch::Approx(0.9f));
    CHECK(LevelOpponents::generatorPowerScale(13, 10.0f) == Catch::Approx(1.3f));
}

TEST_CASE("a suicide struck down goes up in a burning blast that reaches the party and the swarm "
          "once",
          "[level-opponents][suicide]") {
    const auto root = test::scratchDirectory("suicide-blast");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    // Retain SuicideExplosion's radius 6 (80348144), but intentionally include items.
    const s32 rate = GENERATE(30, 60, 120);
    std::array<PlayerRuntime, 3> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 3}, 0);
    players[1].actor.spawn(1, {}, nullptr, Vec3{0}, 0);
    players[2].actor.spawn(2, {}, nullptr, Vec3{0}, 0);
    // The ring meets a player's whole width (col_radius): with that width aside, one 5.5 out is
    // reached as the ring grows, one 6.1 out, past the ring's 6, never.
    players[1].actor.place(Vec3{0, 0, 5.5f + players[1].actor.reach()});
    players[2].actor.place(Vec3{0, 0, 6.1f + players[2].actor.reach()});
    players[0].actor.save().progress().health = 1000;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 2, {}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    const auto bomber = opponents.enemies().spawn(
        EnemySpawn{.kind = kGruntKind, .tier = 1, .algorithm = kSuicideWay, .placed = true}, {});
    REQUIRE(bomber.has_value());
    const auto neighbour = opponents.enemies().spawn(
        EnemySpawn{.kind = kGruntKind, .tier = 1, .position = Vec3{2, 0, 0}, .placed = true}, {});
    REQUIRE(neighbour.has_value());
    const f32 before = opponents.enemies().healthOf(*neighbour);
    std::vector<std::pair<HurtKind, u32>> hurts;
    std::array<s32, 3> contacts{};
    std::array<f32, 3> firstDamage{};
    std::array<f32, 3> firstContact{};
    f32 elapsed = 0;
    usize scenerySteps = 0;
    usize pickupSteps = 0;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.blastScenery = [&](const PickupBlastReach& reach, std::vector<s32>& reached) {
        CHECK(reach.radius <= 6.0f);
        CHECK(reach.damage > 0.0f);
        CHECK(reach.flags == 0x421u);
        if (scenerySteps++ == 0) {
            CHECK(reached.empty());
            reached.push_back(42);
        } else {
            CHECK(reached == std::vector<s32>{42});
        }
    };
    events.hurt = [&](usize player, f32 amount, HurtKind kind, bool, const PlayerImpact& hit) {
        CHECK(amount > 0.0f);
        REQUIRE(player < contacts.size());
        if (contacts[player]++ == 0) {
            firstDamage[player] = amount;
            firstContact[player] = elapsed;
        }
        hurts.emplace_back(kind, hit.flags);
    };
    opponents.strikeEnemy(*bomber, 1000.0f, 0, Vec3{0, 0, 1}, 0, players);
    for (s32 frame = 0; frame < rate * 2; ++frame) {
        elapsed = static_cast<f32>(frame) / static_cast<f32>(rate);
        opponents.update(1, 1.0f / static_cast<f32>(rate), players, {}, host, host, host);
        pickupSteps += opponents.takePickupBlasts().size();
    }
    // Fire, a knock down and an explosion (0x421), felt once.
    REQUIRE(hurts.size() == 2);
    CHECK(contacts == std::array<s32, 3>{1, 1, 0});
    CHECK(firstContact[1] > 0.5f);
    CHECK(firstDamage[1] < firstDamage[0]);
    CHECK(hurts[0].first == HurtKind::Blow);
    CHECK((hurts[0].second & 0x421u) == 0x421u);
    CHECK(opponents.enemies().healthOf(*neighbour) < before);
    CHECK(opponents.missiles().burstCount() == 0);
    CHECK(scenerySteps > 1);
    CHECK(pickupSteps == scenerySteps);
    opponents.close();
}

/** Suicide bombers going up beside a grunt that outlasts many of their blasts, which reach it
 * as they begin; its fixture is written to the scratch folder `name`, one a field alive. */
class WorldWaitField {
public:
    WorldWaitField(f32 damageScale, s32 rate, std::string_view name = "swarm-world-wait")
        : m_rate(rate) {
        const auto root = test::scratchDirectory(name);
        writeMeleeEnemy(root, kGruntKind);
        m_players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 60}, 0); // far out of every reach
        m_opponents.open({m_device, m_world, m_weapons, m_effects, m_audio, root, 1}, m_players);
        m_opponents.enemies().open(m_device, root, nullptr, 8,
                                   EnemyScales{.health = 10.0f, .damage = damageScale}, 1);
        REQUIRE(m_opponents.enemies().loadKind(kGruntKind));
        const auto neighbour = m_opponents.enemies().spawn(
            EnemySpawn{.kind = kGruntKind, .tier = 1, .position = Vec3{2, 0, 0}, .placed = true},
            {});
        REQUIRE(neighbour.has_value());
        m_neighbour = *neighbour;
        m_events.settleBlasts = [] {};
        m_events.advanceLegend = [](f32) {};
        m_events.advanceVictory = [](s32, f32) {};
        m_events.levels = [] {};
        m_events.award = [](s32, s32, bool) {};
        m_events.blastScenery = [](const PickupBlastReach&, std::vector<s32>&) {};
        m_events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    }
    WorldWaitField(const WorldWaitField&) = delete;
    WorldWaitField& operator=(const WorldWaitField&) = delete;
    WorldWaitField(WorldWaitField&&) = delete;
    WorldWaitField& operator=(WorldWaitField&&) = delete;
    ~WorldWaitField() { m_opponents.close(); }

    /** A bomber struck down by nobody `offset` from the grunt, which wanders: its blast begins
     * with the next update. */
    void detonate(const Vec3& offset) {
        const Vec3 at = m_opponents.enemies().positionOf(m_neighbour) + offset;
        const auto bomber = m_opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind,
                                                                   .tier = 1,
                                                                   .algorithm = kSuicideWay,
                                                                   .position = at,
                                                                   .placed = true},
                                                        {});
        REQUIRE(bomber.has_value());
        m_opponents.strikeEnemy(*bomber, 1000.0f, 0, Vec3{0, 0, 1}, -1, m_players);
    }
    /** One update; what the grunt lost in it. */
    f32 step() {
        const f32 before = m_opponents.enemies().healthOf(m_neighbour);
        m_opponents.update(60 / m_rate, 1.0f / static_cast<f32>(m_rate), m_players, {}, m_host,
                           m_host, m_host);
        return before - m_opponents.enemies().healthOf(m_neighbour);
    }
    /** Updates for `seconds`; how many of them hurt the grunt and what it lost over them. */
    std::pair<s32, f32> run(f32 seconds) {
        s32 hurts = 0;
        f32 lost = 0;
        for (s32 frame = 0;
             frame < static_cast<s32>(std::lround(seconds * static_cast<f32>(m_rate))); ++frame) {
            const f32 loss = step();
            hurts += loss > 0.0f ? 1 : 0;
            lost += loss;
        }
        return {hurts, lost};
    }

private:
    s32 m_rate;
    test::FakeRenderDevice m_device;
    LevelWorld m_world;
    ItemArchive m_weapons;
    EffectTrees m_effects;
    LevelSoundscape m_audio;
    std::array<PlayerRuntime, 1> m_players;
    LevelOpponents m_opponents;
    test::OpponentScript m_events;
    test::ScriptedOpponents m_host{m_events};
    s32 m_neighbour = -1;
};

TEST_CASE("one of the swarm struck over two by a blast is held from the world's other effects for "
          "the blast's fade",
          "[level-opponents][enemies][hit-wait]") {
    // ProcessEffects' enemy pass (0x80095BB4-0x80095CCC): a blast passes a body while its
    // fxhittime[0] runs, and a hit over two sets it to the blast's fade, max(1, left + 1/15).
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    // Blasts of four and a half (fifty at 0.09): over two, yet under the five that throws.
    constexpr f32 kSlight = 0.09f;
    SECTION("two blasts together harm it as one does") {
        WorldWaitField alone{kSlight, rate};
        alone.detonate({-2, 0, 0});
        const auto [hurtsAlone, lostAlone] = alone.run(2.0f);
        REQUIRE(hurtsAlone == 1);
        REQUIRE(lostAlone > 2.0f);
        WorldWaitField together{kSlight, rate, "swarm-world-wait-together"};
        together.detonate({-2, 0, 0});
        together.detonate({-2, 0, -1});
        const auto [hurts, lost] = together.run(2.0f);
        CHECK(hurts == 1);
        CHECK(lost == Catch::Approx(lostAlone));
    }
    SECTION("a blast over it while an earlier one holds it passes it, one after the hold strikes") {
        WorldWaitField field{kSlight, rate};
        field.detonate({-2, 0, 0});
        const auto [first, lostFirst] = field.run(0.25f);
        REQUIRE(first == 1);
        field.detonate({-2, 0, -1});
        const auto [held, lostHeld] = field.run(0.5f);
        CHECK(held == 0);
        CHECK(lostHeld == 0.0f);
        // The first blast's second, and its fifteenth more, are out by 1.2 seconds in.
        (void)field.run(0.5f);
        field.detonate({-2, 0, 1});
        const auto [after, lostAfter] = field.run(0.5f);
        CHECK(after == 1);
        CHECK(lostAfter == Catch::Approx(lostFirst));
    }
    SECTION("a hit of two or less holds nothing") {
        // A blast of one (fifty at a fiftieth) strikes it again on every update it harms.
        WorldWaitField field{0.02f, rate};
        field.detonate({-2, 0, 0});
        const auto [hurts, lost] = field.run(2.0f);
        CHECK(hurts > 1);
        CHECK(lost > 0.0f);
    }
}

TEST_CASE("a lob sent back onto its thrower strikes it through the world's wait, and holds it "
          "from the world's effects through its burst",
          "[level-opponents][enemies][hit-wait][enemy-reflect][assets]") {
    // A missile's fade is its hit effect's length when it has one (0x800950F0-0x8009515C): a
    // zombie's lob turned back by armour retraces its arc onto the zombie, whose fxhittime[0]
    // then keeps the burst it leaves off it. The missile itself keeps StartMissile's 0x01000000
    // (0x80030988), so it strikes the zombie even while an earlier effect holds it.
    const auto root =
        test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2").parent_path().parent_path().parent_path();
    const s32 rate = GENERATE(30, 60);
    const bool held = GENERATE(false, true);
    CAPTURE(rate, held);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 20}, 0);
    players[0].actor.save().progress().inventory.addPowerup(powerup::kArmor, armor::kReflect, 0, 1);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    constexpr s32 kZombie = 13;
    opponents.enemies().open(device, root, nullptr, 4, EnemyScales{.health = 10.0f}, 1);
    REQUIRE(opponents.enemies().loadKind(kZombie));
    // Placed with no way, its strength makes it a lobber that stands and throws.
    const auto bomber = opponents.enemies().spawn(
        EnemySpawn{.kind = kZombie, .tier = kBomberStrength, .algorithm = 0, .placed = true}, {});
    REQUIRE(bomber.has_value());
    if (held) {
        opponents.enemies().holdHits(*bomber, Enemies::kWorldWait, 100.0f);
    }
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.blastScenery = [](const PickupBlastReach&, std::vector<s32>&) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    // Struck by its own lob, then the burst's harm is spent before the hold runs out.
    constexpr f32 kWatch = 0.85f;
    std::vector<f32> falls;
    f32 health = opponents.enemies().healthOf(*bomber);
    for (s32 frame = 1; frame <= rate * 8; ++frame) {
        opponents.update(60 / rate, 1.0f / static_cast<f32>(rate), players, {}, host, host, host);
        const f32 now = opponents.enemies().healthOf(*bomber);
        const f32 elapsed = static_cast<f32>(frame) / static_cast<f32>(rate);
        if (now < health) {
            falls.push_back(elapsed);
        }
        health = now;
        if (!falls.empty() && elapsed > falls.front() + kWatch) {
            break;
        }
    }
    REQUIRE_FALSE(falls.empty());
    CHECK(falls.size() == 1);
    opponents.close();
}

/** How the fighter of `writeFighting` attacks. */
enum class FieldAttack : u8 {
    Claw,  ///< what stands within ten of its root, on each of the three frames it plays, for ten
    Stomp, ///< a ring from its root spreading to ten over half a second, of ten that knocks down
    Shot,  ///< a shot of ten, half a unit wide, straight at the player at thirty a second
};

/** Writes a fighter of its own making under `root`: `name`'s CRITTER record, of descriptor
 * `kind`, with its tree in `archive`, a unit wide. Once a player comes within five (twenty for a
 * shot), its ATTACK strikes as `attack` says, and then waits a hundred seconds before striking
 * again. */
void writeFighting(const std::filesystem::path& root, const std::filesystem::path& archive,
                   std::string_view name, CombatantKind kind,
                   FieldAttack attack = FieldAttack::Claw) {
    std::filesystem::create_directories(root / "critter");
    std::filesystem::create_directories(archive / "models");
    std::filesystem::create_directories(archive / "textures");
    writeTextFile(archive / "models/body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
      {"index":0,"name":"BODY","file":"models/body.obj","meshTriangles":1}]})");
    writeFile(archive / "textures/skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
      {"index":0,"name":"SKIN","file":"textures/skin.png","width":2,"height":2,"flags":0}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"BODY",
      "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
      "sequences":[{"name":"STEP","frames":3}]},
      {"name":"SHOT","nodes":[{"name":"SHOT","object":"BODY","parent":-1,"position":[0,0,0]}],
      "sequences":[{"name":"FLY","frames":3}]}]})");
    std::string strike;
    std::string harm;
    switch (attack) {
    case FieldAttack::Claw:
        strike = R"("type":128,"target":{"maxDistance":5},"frameStart":0,"frameEnd":2)";
        harm = R"("type":0,"maxDistance":10,"damage":10)";
        break;
    case FieldAttack::Stomp:
        strike = R"("type":130,"target":{"maxDistance":5},"frameStart":0,"frameEnd":0)";
        harm = R"("type":3,"maxDistance":10,"minDot":-1,"damage":10,"flags":32,"sfxIndex":0)";
        break;
    case FieldAttack::Shot:
        strike = R"("type":132,"target":{"maxDistance":20},"frameStart":0)";
        harm = R"("type":1,"behaviorFlags":9,"radius":0.5,"damage":10,"minSpeed":30,)"
               R"("maxSpeed":30,"sfxIndex":1)";
        break;
    }
    writeTextFile(root / "critter" / std::format("{}.json", name),
                  std::format(R"({{
      "descriptors":[{{"prefix":"BODY","name":"{}","type":{}}}],
      "types":[{{"moveCount":3,"maxHealth":100,"radius":1,"wallRadius":1}}],
      "moves":[{{"name":"READY","anim":"STEP","type":32,"interrupt":60}},
        {{"name":"ATTACK","anim":"STEP","priority":20,{},"damage0":0,"cooldown":100}},
        {{"name":"DEATH","anim":"STEP","type":17,"priority":999}}],
      "damages":[{{{}}}],
      "sounds":[{{"name":"NULLFX","life":0.5}},{{"name":"SHOT","life":2}}]}})",
                              name, static_cast<s32>(kind), strike, harm));
}

/** A clawing golem or boss of its own making at the origin, the one player three ahead of it
 * and a grunt three to that player's side, both within its claw's reach. One that stomps
 * instead has an asleep grunt there; one that shoots has the player twelve ahead and an asleep
 * grunt in the shot's way, six ahead. */
class SwarmBlowField {
public:
    SwarmBlowField(bool boss, s32 rate, FieldAttack attack = FieldAttack::Claw) : m_rate(rate) {
        const auto root = test::scratchDirectory(
            std::format("swarm-{}-{}", boss ? "boss" : "golem", static_cast<s32>(attack)));
        writeMeleeEnemy(root, kGruntKind);
        const char realm = m_world.ref().name.empty() ? 'G' : m_world.ref().name.front();
        if (boss) {
            writeFighting(root, root / "MONSTERS/YETI", "YETI", CombatantKind::Boss, attack);
        } else {
            writeFighting(root, root / "MONSTERS/GOLEM" / std::format("LEVEL{}", realm), "GOLEM",
                          CombatantKind::Golem, attack);
        }
        const bool shot = attack == FieldAttack::Shot;
        m_players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, shot ? 12.0f : 3.0f}, 0);
        m_opponents.open({m_device, m_world, m_weapons, m_effects, m_audio, root, 1}, m_players);
        m_opponents.enemies().open(m_device, root, nullptr, 8, EnemyScales{.health = 10.0f}, 1);
        REQUIRE(m_opponents.enemies().loadKind(kGruntKind));
        const auto grunt =
            m_opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind,
                                                   .tier = 1,
                                                   .position = shot ? Vec3{0, 0, 6} : Vec3{3, 0, 3},
                                                   .placed = true,
                                                   .asleep = attack != FieldAttack::Claw},
                                        {});
        REQUIRE(grunt.has_value());
        m_grunt = *grunt;
        if (boss) {
            REQUIRE(m_opponents.bosses().spawn(boss_type::kYeti, Vec3{0}, 0));
            m_opponents.bosses().wake();
        } else {
            REQUIRE(m_opponents.critters().spawnGolem(Vec3{0}, 0).has_value());
        }
        m_events.award = [this](s32, s32, bool) { ++m_awards; };
        m_events.hurt = [this](usize, f32 amount, HurtKind, bool, const PlayerImpact&) {
            m_playerHurts.push_back(amount);
        };
    }
    SwarmBlowField(const SwarmBlowField&) = delete;
    SwarmBlowField& operator=(const SwarmBlowField&) = delete;
    SwarmBlowField(SwarmBlowField&&) = delete;
    SwarmBlowField& operator=(SwarmBlowField&&) = delete;
    ~SwarmBlowField() { m_opponents.close(); }

    Enemies& enemies() { return m_opponents.enemies(); }
    s32 grunt() const { return m_grunt; }
    /** What the level awarded for the swarm's losses. */
    s32 awards() const { return m_awards; }
    /** What the grunt loses over `seconds` of updates. */
    f32 run(f32 seconds) {
        const f32 before = enemies().healthOf(m_grunt);
        for (s32 frame = 0;
             frame < static_cast<s32>(std::lround(seconds * static_cast<f32>(m_rate))); ++frame) {
            const f32 was = enemies().healthOf(m_grunt);
            m_opponents.update(60 / m_rate, 1.0f / static_cast<f32>(m_rate), m_players, {}, m_host,
                               m_host, m_host);
            if (enemies().healthOf(m_grunt) < was) {
                ++m_struck;
                m_heldWhenStruck.push_back(enemies().hitWaiting(m_grunt, Enemies::kWorldWait));
            }
        }
        return before - enemies().healthOf(m_grunt);
    }
    /** The updates in which the grunt lost health. */
    s32 struck() const { return m_struck; }
    /** Whether the world's wait held the grunt after each update it lost health in. */
    const std::vector<bool>& heldWhenStruck() const { return m_heldWhenStruck; }
    /** What the player was dealt, a hurt at a time. */
    const std::vector<f32>& playerHurts() const { return m_playerHurts; }

private:
    s32 m_rate;
    test::FakeRenderDevice m_device;
    LevelWorld m_world;
    ItemArchive m_weapons;
    EffectTrees m_effects;
    LevelSoundscape m_audio;
    std::array<PlayerRuntime, 1> m_players;
    LevelOpponents m_opponents;
    test::OpponentScript m_events;
    test::ScriptedOpponents m_host{m_events};
    s32 m_grunt = -1;
    s32 m_awards = 0;
    s32 m_struck = 0;
    std::vector<bool> m_heldWhenStruck;
    std::vector<f32> m_playerHurts;
};

TEST_CASE("one of the swarm beside a player a golem claws is struck too, earning nobody anything",
          "[level-opponents][enemies][swarm-blow]") {
    // CritterDoDamage meets the swarm in a blow's reach after the players
    // (CritterNodeEnemyCollide, 0x800359F0), and damage_enemy credits no player (enemy.c
    // 5954-6150): the claw's three frames strike the grunt ten each, whatever the rate.
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    SwarmBlowField field{false, rate};
    CHECK(field.run(2.0f) == Catch::Approx(30.0f));
    CHECK(field.awards() == 0);
}

TEST_CASE("a golem's claw passes one of the swarm while the world's wait holds it",
          "[level-opponents][enemies][swarm-blow][hit-wait]") {
    // CritterNodeEnemyCollide skips an enemy while its fxhittime[0] runs (0x80035ADC-0x80035AF0).
    SwarmBlowField field{false, 30};
    field.enemies().holdHits(field.grunt(), Enemies::kWorldWait, 100.0f);
    CHECK(field.run(2.0f) == 0.0f);
}

TEST_CASE("a boss's claw strikes one of the swarm beside the player it aims at",
          "[level-opponents][enemies][swarm-blow]") {
    // A boss is a critter of the pool too (boss.c 675, ProcessCritterList), whose CritterDoDamage
    // meets the swarm as a great one's does.
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    SwarmBlowField field{true, rate};
    CHECK(field.run(2.0f) == Catch::Approx(30.0f));
    CHECK(field.awards() == 0);
}

TEST_CASE("a golem's stomp harms one of the swarm it spreads over once, earning nobody anything",
          "[level-opponents][enemies][swarm-effect][hit-wait]") {
    // CritterDoTexmodNode gives a golem's ring flag 8 (critter.c 2534-2540), so ProcessEffects'
    // enemy pass strikes the swarm under it, a sleeper too (sfx.c 3025-3089), for no player. Its
    // hit over two holds the grunt from the rest of the ring (fxhittime[0], its fade a second).
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    SwarmBlowField field{false, rate, FieldAttack::Stomp};
    REQUIRE(field.enemies().observe(field.grunt())->asleep);
    CHECK(field.run(2.0f) > 2.0f);
    CHECK(field.struck() == 1);
    CHECK(field.heldWhenStruck() == std::vector<bool>{true});
    CHECK(field.awards() == 0);
    CHECK_FALSE(field.playerHurts().empty()); // the player beside it too
}

TEST_CASE("a golem's stomp passes one of the swarm while the world's wait holds it",
          "[level-opponents][enemies][swarm-effect][hit-wait]") {
    // The enemy pass skips an enemy while its fxhittime[0] runs (sfx.c 3043-3046).
    SwarmBlowField field{false, 30, FieldAttack::Stomp};
    field.enemies().holdHits(field.grunt(), Enemies::kWorldWait, 100.0f);
    CHECK(field.run(2.0f) == 0.0f);
}

TEST_CASE("a golem's shot strikes one of the swarm in its way and goes no further",
          "[level-opponents][enemies][swarm-effect][hit-wait]") {
    // The flying pass strikes the first enemy MissileCollideEnemy meets once no player has
    // stopped the shot, for no player, and the shot ends there (sfx.c 3091-3157), holding it for
    // the shot's fade (sfx.c 3119-3123).
    const s32 rate = GENERATE(30, 60);
    CAPTURE(rate);
    SwarmBlowField field{false, rate, FieldAttack::Shot};
    CHECK(field.run(2.0f) > 2.0f);
    CHECK(field.struck() == 1);
    CHECK(field.heldWhenStruck() == std::vector<bool>{true});
    CHECK(field.awards() == 0);
    // The grunt it wakes may come at the player, but the shot of ten never gets there.
    CHECK(std::ranges::find(field.playerHurts(), 10.0f) == field.playerHurts().end());
}

TEST_CASE("a detonated suicide stops drawing its body but ordinary enemies retain their fall",
          "[level-opponents][suicide]") {
    const auto root = test::scratchDirectory("suicide-body-removal");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const s32 way = GENERATE(kSuicideWay, kChaseWay);
    const auto id =
        enemies.spawn(EnemySpawn{.kind = kGruntKind, .algorithm = way, .placed = true}, {});
    REQUIRE(id);
    enemies.draw(device, Mat4{1}, WorldLighting{});
    REQUIRE_FALSE(device.draws.empty());
    device.draws.clear();
    EnemyHit hit;
    hit.damage = 1000;
    enemies.hurt(*id, hit);
    enemies.draw(device, Mat4{1}, WorldLighting{});
    CHECK(device.draws.empty() == (way == kSuicideWay));
    const auto bursts = enemies.takeBursts();
    CHECK(bursts.size() == (way == kSuicideWay ? 1 : 0));
    device.draws.clear();
    enemies.update(2, 1.0f / 30, {});
    enemies.draw(device, Mat4{1}, WorldLighting{});
    CHECK(device.draws.empty() == (way == kSuicideWay));
    CHECK(enemies.takeBursts().empty());
}

TEST_CASE("a running suicide cries audibly and scatters animated fragments when its fuse ends",
          "[level-opponents][suicide][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/ICE/ANIM.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("audio/COMMON.vbk");
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    REQUIRE(weapons.load(root / "WEAPONS"));
    EffectTrees effects;
    AudioMixer mixer(48000);
    SoundPlayer sound(mixer);
    LevelSoundscape audio;
    audio.open(root, &sound, nullptr);
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 12}, 0);
    players[0].actor.save().progress().health = 1000;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 1, {}, 1);
    REQUIRE(opponents.enemies().loadKind(16));
    const auto bomber = opponents.enemies().spawn(
        EnemySpawn{.kind = 16, .tier = kSuicideStrength, .algorithm = 0, .placed = true}, {});
    REQUIRE(bomber);
    opponents.enemies().draw(device, Mat4{1}, WorldLighting{});
    REQUIRE_FALSE(device.draws.empty());
    device.draws.clear();
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    for (s32 frame = 0; frame < 120 && sound.voiceCount() == 0; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE(opponents.enemies().alive(*bomber));
    REQUIRE(sound.voiceCount() == 1);
    std::array<f32, 8192> samples{};
    mixer.mix(samples);
    CHECK(std::ranges::any_of(samples, [](f32 value) { return value != 0; }));
    SECTION("detonates on contact or fuse expiry") {}
    SECTION("a lethal player hit detonates it instead of dissolving its body") {
        EnemyHit hit;
        hit.damage = 1000;
        hit.player = 0;
        opponents.enemies().hurt(*bomber, hit);
        opponents.enemies().draw(device, Mat4{1}, WorldLighting{}, nullptr, &weapons);
        CHECK(device.draws.empty());
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    for (s32 frame = 0; frame < 300 && opponents.enemies().alive(*bomber); ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE_FALSE(opponents.enemies().alive(*bomber));
    REQUIRE(sound.voiceCount() >= 2);
    opponents.enemies().draw(device, Mat4{1}, WorldLighting{}, nullptr, &weapons);
    CHECK(device.draws.empty());
    opponents.enemies().drawShadows(device, Mat4{1}, Vec3{0, 10, 20}, WorldLighting{});
    CHECK(device.draws.empty());
    const EffectTrees::Effect* fragments = nullptr;
    for (usize i = 0; i < effects.count(); ++i) {
        if (effects.effect(i).name == "SUICIDEEXP") {
            fragments = &effects.effect(i);
        }
    }
    REQUIRE(fragments != nullptr);
    fragments->model->draw(device, Mat4{1}, fragments->transform(), WorldLighting{},
                           fragments->pose.matrices());
    REQUIRE_FALSE(device.draws.empty());
    REQUIRE_FALSE(device.draws.front().vertices.empty());
    const Vec3 firstVertex = device.draws.front().vertices.front().position;
    device.draws.clear();
    effects.update(0.3f);
    fragments->model->draw(device, Mat4{1}, fragments->transform(), WorldLighting{},
                           fragments->pose.matrices());
    REQUIRE_FALSE(device.draws.empty());
    CHECK(glm::distance(device.draws.front().vertices.front().position, firstVertex) > 0.1f);
    effects.clear();
    opponents.close();
    audio.close();
    mixer.mix(samples);
    sound.update();
}

TEST_CASE("a recorded bomber cry shares where it began and each machine's listener pans it",
          "[level-opponents][suicide][native-combat-audio][local-rewind]") {
    const auto root = test::bomberArchive();
    const std::array<test::NativeSoundSample, 1> samples{{{24000, std::vector<s16>(24000, 4096)}}};
    test::writeNativeSoundBank(
        root / "audio/COMMON",
        R"({"sounds":[{"name":"S_SUICIDE_YELL","sequence":[{"sample":0}]}]})", samples);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    audio.open(root, nullptr, nullptr);
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 12}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto bomber = enemies.spawn(
        EnemySpawn{.kind = kGruntKind, .tier = 1, .algorithm = kSuicideWay, .placed = true}, {});
    REQUIRE(bomber);
    SceneSoundEvents recorder;
    recorder.open(1, nullptr);
    audio.recordTo(&recorder);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    struct Heard {
        SceneSoundEvents::Frame frame;
        NativeStateDigest::Digest shared{};
    };
    const auto hear = [&](u64 tick, const AmbientEar& ear) {
        recorder.beginTick(tick);
        audio.prepareRecordedFrame(ear);
        {
            const auto scope = audio.soundScope({30, 0, 1}, 1);
            opponents.update(2, 1.0f / 30, players, {}, host, host, host);
            opponents.gatherLoops();
        }
        Heard heard{recorder.endFrame()};
        NativeStateDigest digest;
        REQUIRE(opponents.appendNativeFollowupDigest(digest));
        heard.shared = digest.finish();
        return heard;
    };
    const AmbientEar west{{-15, 10, 30}, {1, 0, 0}};
    const AmbientEar east{{15, 10, 30}, {1, 0, 0}};
    auto before = std::make_unique<LevelOpponents::LocalSnapshot>();
    EffectTrees::LocalSnapshot effectsBefore;
    // The bomber sees the player, burns its fuse and cries out where it stood as its run
    // begins; the tick of that cry is heard through each machine's camera in turn.
    u64 tick = 0;
    std::optional<Heard> fromWest;
    while (!fromWest && tick < 120) {
        ++tick;
        REQUIRE(opponents.saveLocal(*before));
        effects.saveLocal(effectsBefore);
        auto heard = hear(tick, west);
        if (!heard.frame.loops.empty()) {
            fromWest = std::move(heard);
        }
    }
    REQUIRE(fromWest);
    // One native tick heard through two machines' solo cameras, either side of the bomber.
    REQUIRE(opponents.restoreLocal(*before));
    REQUIRE(effects.restoreLocal(effectsBefore));
    const auto fromEast = hear(tick, east);
    REQUIRE(fromWest->frame.loops.size() == 1);
    REQUIRE(fromEast.frame.loops.size() == 1);
    const auto& westCry = fromWest->frame.loops.front();
    const auto& eastCry = fromEast.frame.loops.front();
    CHECK(westCry.key == eastCry.key);
    CHECK(westCry.payload.start == eastCry.payload.start);
    CHECK(westCry.payload.volume == eastCry.payload.volume);
    CHECK(westCry.payload.pan == Catch::Approx(0.4472136f));
    CHECK(eastCry.payload.pan == Catch::Approx(-0.4472136f));
    CHECK(fromWest->shared == fromEast.shared);
    // Under way, the cry follows this machine's listener without starting over.
    const auto later = hear(tick + 1, west);
    REQUIRE(later.frame.loops.size() == 1);
    CHECK(later.frame.loops.front().key == eastCry.key);
    CHECK(later.frame.loops.front().payload.start == eastCry.payload.start);
    CHECK(later.frame.loops.front().payload.pan == Catch::Approx(westCry.payload.pan));
    audio.recordTo(nullptr);
    recorder.close();
    opponents.close();
    audio.close();
}

TEST_CASE("in the town a suicide leaves a poison cloud that turns through its three trees and "
          "gasses the party while it hangs",
          "[level-opponents][suicide][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G1")));
    ItemArchive weapons;
    REQUIRE(weapons.load(root / "WEAPONS"));
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    const Vec3 ground{24.375f, 0.0078125f, 2.5f};
    players[0].actor.spawn(0, {}, nullptr, ground, 0);
    players[0].actor.save().progress().health = 1000;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    REQUIRE(opponents.enemies().loadKind(13));
    const auto bomber =
        opponents.enemies().spawn(EnemySpawn{.kind = 13,
                                             .tier = 1,
                                             .algorithm = kSuicideWay,
                                             .position = ground + Vec3{2.0f, 0.0f, 0.0f},
                                             .placed = true,
                                             .priority = EnemySpawn::Priority::Visible},
                                  {});
    REQUIRE(bomber.has_value());
    std::vector<HurtKind> hurts;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [&](usize, f32, HurtKind kind, bool, const PlayerImpact&) {
        hurts.push_back(kind);
    };
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    opponents.strikeEnemy(*bomber, 1000.0f, 0, Vec3{0, 0, 1}, 0, players);
    std::vector<std::string> seen;
    for (s32 frame = 0; frame < 150; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
        effects.update(1.0f / 30);
        for (usize e = 0; e < effects.count(); ++e) {
            const std::string& name = effects.effect(e).name;
            if (std::ranges::find(seen, name) == seen.end()) {
                seen.push_back(name);
            }
        }
    }
    for (const std::string_view tree : {"POISONEXP1", "POISONEXP2", "POISONEXP3", "SUICIDEEXP"}) {
        CHECK(std::ranges::find(seen, tree) != seen.end());
    }
    CHECK(std::ranges::find(seen, "EXPLOSION") == seen.end());
    // Gassed every half second while the cloud harms: more than once, never as a blow.
    CHECK(hurts.size() >= 3);
    CHECK(std::ranges::all_of(hurts, [](HurtKind kind) { return kind == HurtKind::Gas; }));
    opponents.close();
    effects.clear();
}

TEST_CASE("a garm brood's corpse bursts where it lay, then its shot flies on at the party",
          "[level-opponents][death-shot][assets]") {
    const Vec3 toward = GENERATE(Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{-0.6f, 0, -0.8f});
    const auto root =
        test::assetOrSkip("MONSTERS/GRM/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, toward * 14.0f, 0);
    players[0].actor.save().progress().health = 1000;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 2, {}, 1);
    REQUIRE(opponents.enemies().loadKind(kGarmBroodKind));
    const auto brood = opponents.enemies().spawn(
        EnemySpawn{.kind = kGarmBroodKind, .tier = 3, .placed = true}, {});
    REQUIRE(brood.has_value());
    std::vector<std::pair<f32, u32>> hurts;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [&](usize, f32 amount, HurtKind kind, bool, const PlayerImpact& hit) {
        CHECK(kind == HurtKind::Blow);
        hurts.emplace_back(amount, hit.flags);
    };
    const auto step = [&] {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
        effects.update(1.0f / 30);
    };
    const auto showing = [&](std::string_view tree) {
        for (usize e = 0; e < effects.count(); ++e) {
            if (effects.effect(e).name == tree) {
                return true;
            }
        }
        return false;
    };
    const auto checkFacing = [&](std::string_view tree) {
        bool found = false;
        for (usize e = 0; e < effects.count(); ++e) {
            if (effects.effect(e).name == tree) {
                found = true;
                CHECK(glm::dot(Vec3{effects.effect(e).transform()[2]}, toward) > 0.99f);
            }
        }
        REQUIRE(found);
    };
    step();
    opponents.strikeEnemy(*brood, 1000.0f, 0, Vec3{0, 0, 1}, 0, players);
    s32 frames = 0;
    while (opponents.enemies().count() > 0 && frames < 300) {
        step();
        ++frames;
    }
    REQUIRE(frames < 300);
    // As the corpse goes its burst is held where it lay and the unseen shot with it.
    REQUIRE(opponents.missiles().count() == 1);
    CHECK(opponents.missiles().missile(0).heldLeft > 0.0f);
    CHECK(showing("DEATHFX1"));
    checkFacing("DEATHFX1");
    CHECK_FALSE(showing("DEATHFX2"));
    const Vec3 lay = opponents.missiles().missile(0).position;
    while (showing("DEATHFX1") && frames < 400) {
        step();
        ++frames;
    }
    REQUIRE(frames < 400);
    // The burst over, the shot is still where it lay; it then flies on toward the party at
    // twenty a second, hurting the one it passes through for fifty with a knock-down, as it
    // reaches them and again a quarter of a second on, still within it.
    REQUIRE(opponents.missiles().count() == 1);
    CHECK(opponents.missiles().missile(0).position == lay);
    CHECK(hurts.empty());
    step();
    CHECK(showing("DEATHFX2"));
    checkFacing("DEATHFX2");
    for (s32 frame = 0; frame < 30; ++frame) {
        step();
    }
    REQUIRE(hurts.size() == 2);
    for (const auto& [amount, flags] : hurts) {
        CHECK(amount == 50.0f);
        CHECK(flags == 0x100020u);
    }
    for (s32 frame = 0; frame < 90; ++frame) {
        step();
    }
    CHECK(opponents.missiles().count() == 0);
    CHECK_FALSE(showing("DEATHFX2"));
    opponents.close();
    effects.clear();
}

TEST_CASE("a shrinker worn shrinks the swarm: their blows land low for half without a power "
          "blow's growth or knock-back, their missiles are thrown small, and hits on them count "
          "double; a boss's arena leaves them whole",
          "[level-opponents][enemy-melee][shrink]") {
    const bool shrinking = GENERATE(false, true);
    const auto root = test::scratchDirectory("enemy-melee-shrink");
    writeMeleeEnemy(root, kGruntKind);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(2, {}, nullptr, Vec3{0, 0, 2}, 0);
    auto& progress = players[0].actor.save().progress();
    progress.health = 1000;
    progress.inventory.addPowerup(powerup::kSpecial, powerup::kEnemyShrink, 0, 60);
    progress.inventory.powerups[0].on = shrinking;
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.enemies().open(device, root, nullptr, 1, {}, 1);
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    const auto id =
        opponents.enemies().spawn(EnemySpawn{.kind = kGruntKind, .tier = 1, .placed = true}, {});
    REQUIRE(id.has_value());
    std::vector<f32> amounts;
    std::vector<u32> flags;
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [&](usize i, f32 amount, HurtKind, bool, const PlayerImpact& hit) {
        CHECK(i == 0);
        amounts.push_back(amount);
        flags.push_back(hit.flags);
    };
    for (s32 frame = 0; frame < 300 && amounts.size() < 8; ++frame) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    }
    REQUIRE(amounts.size() == 8);
    const f32 scale = shrinking ? 0.667f : 1.0f;
    CHECK(opponents.enemies().shrink() == Catch::Approx(scale));
    CHECK(opponents.critters().count() == 0);
    CHECK(opponents.missiles().shrink() == Catch::Approx(scale));
    // The grunt strikes for its fight, the eighth blow a power blow half as much again with
    // a knock-back; shrunk, every blow is half, low, and no more than the rest.
    const f32 fight = amounts[0] / (shrinking ? 0.5f : 1.0f);
    for (usize i = 0; i < amounts.size(); ++i) {
        CAPTURE(i);
        const bool power = i == 7;
        if (shrinking) {
            CHECK(amounts[i] == Catch::Approx(0.5f * fight));
            CHECK((flags[i] & damage::kLow) != 0);
            CHECK((flags[i] & damage::kKnockBack) == 0);
        } else {
            CHECK(amounts[i] == Catch::Approx(power ? 1.5f * fight : fight));
            CHECK((flags[i] & damage::kLow) == 0);
            CHECK(((flags[i] & damage::kKnockBack) != 0) == power);
        }
    }
    // A hit on it counts double while it is shrunk.
    const f32 before = opponents.enemies().healthOf(*id);
    opponents.strikeEnemy(*id, 4.0f, 0, Vec3{0, 0, -1}, 0, players);
    const f32 through = 4.0f - enemyKind(kGruntKind).armor;
    REQUIRE(through > 1.0f);
    CHECK(before - opponents.enemies().healthOf(*id) ==
          Catch::Approx(shrinking ? 2.0f * through : through));
    opponents.close();
}
TEST_CASE("generator population includes tower-waiting players but excludes quit participants",
          "[level-opponents][multiplayer][generator-presence][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(3, {}, nullptr, {10000, 0, 0}, 0);
    players[1].actor.spawn(1, {}, nullptr, {10000, 0, 0}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    const auto expected = [&](s32 count) {
        return static_cast<usize>(
            std::ranges::count_if(world.layout().itemInstances(), [&](const ItemInstance& item) {
                return world.layout().itemInfos()[static_cast<usize>(item.info)].type ==
                           ItemInfo::kGenerator &&
                       shownToParty(item.minPlayers, count);
            }));
    };
    const usize pair = expected(2);
    const usize solo = expected(1);
    REQUIRE(pair > solo);
    REQUIRE(opponents.generators().obstacles().size() == pair);
    ViewVolume away;
    away.position = {10000, 0, 0};
    opponents.generators().setView(away);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    players[1].life = PlayerLife::InTower;
    opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    CHECK(opponents.generators().obstacles().size() == pair);
    players[1].departed = true;
    opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    CHECK(opponents.generators().obstacles().size() == solo);
    opponents.close();
}
TEST_CASE("the swamp's statues play their waking before the great ones stand",
          "[level-opponents][forest-entrance][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELD1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GOLEM/levelD/ANIM.PS2");
    test::assetOrSkip("MONSTERS/GAR_EAGL/ANIM.PS2");
    struct Statue {
        const char* name;
        Vec3 where;
        CombatantKind kind;
        s32 wakingFrames; ///< of its ACTIVE sequence
        s32 wakingRate;
    };
    const Statue statue = GENERATE(
        Statue{"golem", {124.921875f, 18.2421875f, -17.3125f}, CombatantKind::Golem, 15, 60},
        Statue{"gargoyle", {-5.5f, 12.046875f, -34.1875f}, CombatantKind::Gargoyle, 85, 30});
    CAPTURE(statue.name);
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("D1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    // Stood just inside its sight, so that the first update wakes it.
    players[0].actor.spawn(0, {}, nullptr, statue.where + Vec3{0, 0, 8}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    std::optional<usize> index;
    for (usize i = 0; i < opponents.statues().count(); ++i) {
        if (opponents.statues().placement(i).kind == statue.kind &&
            glm::distance(opponents.statues().positionOf(i), statue.where) < 1.0f) {
            index = i;
        }
    }
    REQUIRE(index.has_value());
    REQUIRE_FALSE(opponents.statues().woken(*index));
    const u64 instance = opponents.statues().instanceOf(*index);
    const usize critters = opponents.critters().count();
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    // Its waking plays out in view, the statue changing shape as it does; then it is gone and
    // the great one stands in its place.
    std::vector<f64> shapes;
    std::vector<usize> counts;
    s32 rising = 0;
    bool woken = false;
    for (s32 i = 0; i < 600; ++i) {
        opponents.update(2, 1.0f / 30, players, {}, host, host, host);
        std::optional<usize> at;
        for (usize s = 0; s < opponents.statues().count(); ++s) {
            if (opponents.statues().instanceOf(s) == instance) {
                at = s;
            }
        }
        if (!at.has_value()) {
            break;
        }
        woken = woken || opponents.statues().woken(*at);
        if (!opponents.statues().rising(*at)) {
            continue;
        }
        ++rising;
        device.draws.clear();
        opponents.statues().draw(device, Mat4{1}, WorldLighting{});
        f64 signature = 0.0;
        usize vertices = 0;
        for (const auto& draw : device.draws) {
            for (const auto& vertex : draw.vertices) {
                signature += vertex.position.x + 3.0 * vertex.position.y + 7.0 * vertex.position.z;
            }
            vertices += draw.vertices.size();
        }
        shapes.push_back(signature);
        counts.push_back(vertices);
    }
    CAPTURE(rising, shapes, counts, opponents.statues().count(), opponents.critters().count());
    CHECK(woken);
    const s32 expected = CritterStatues::activeTicks(statue.wakingFrames, statue.wakingRate) / 2;
    CHECK(rising >= expected - 1);
    CHECK(rising <= expected + 1);
    CHECK(std::ranges::all_of(counts, [](usize v) { return v > 0; }));
    std::vector<f64> distinct = shapes;
    std::ranges::sort(distinct);
    distinct.erase(std::ranges::unique(distinct).begin(), distinct.end());
    CHECK(distinct.size() >= 5);
    CHECK(opponents.critters().count() == critters + 1);
    opponents.close();
}

/** A one-triangle swarm kind whose archive also holds the burst trees named. */
void writeBurstingEnemy(const std::filesystem::path& root, s32 kind,
                        std::span<const std::string_view> bursts) {
    writeMeleeEnemy(root, kind);
    const std::string prefix{enemyKind(kind).prefix};
    const auto archive = root / "MONSTERS" / prefix;
    std::string trees = R"({"trees":[{"name":")" + prefix + R"(1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":2,"rate":30}]})";
    for (const std::string_view burst : bursts) {
        trees += R"(,{"name":")" + std::string(burst) + R"(",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"ACTIVE","frames":4,"rate":30}]})";
    }
    writeTextFile(archive / "animations.json", trees + "]}");
}

TEST_CASE("births burst with the first loaded kind's GENFX trees, by tier, for the kinds up to it "
          "whose reach is past two",
          "[level-opponents][enemy-births]") {
    constexpr s32 kHand = 22;
    constexpr s32 kImp = 23;
    constexpr s32 kWarlock = 24;
    const auto root = test::scratchDirectory("enemy-births");
    writeMeleeEnemy(root, kHand);
    const std::array impBursts{std::string_view{"GENFX1"}, std::string_view{"GENFX2"}};
    writeBurstingEnemy(root, kImp, impBursts);
    const std::array warlockBursts{std::string_view{"GENFX3"}};
    writeBurstingEnemy(root, kWarlock, warlockBursts);
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 40}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    // No level geometry: the bodies stand where they are put.
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 8, {}, 1);
    REQUIRE(enemies.loadKind(kHand));
    REQUIRE(enemies.loadKind(kImp));
    REQUIRE(enemies.loadKind(kWarlock));
    const auto stand = [&](s32 kind, s32 tier, const Vec3& at) {
        EnemySpawn spawn;
        spawn.kind = kind;
        spawn.tier = tier;
        spawn.placed = true;
        spawn.position = at;
        REQUIRE(enemies.spawn(spawn, {}));
    };
    stand(kImp, 1, {10, 0, 0});
    stand(kImp, 2, {20, 0, 0});
    stand(kImp, 3, {30, 0, 0});     // no GENFX3 of its own: the first burst stands in
    stand(kHand, 1, {40, 0, 0});    // a small kind, its reach within two
    stand(kWarlock, 1, {50, 0, 0}); // after the kind that lent the bursts
    stand(kImp, kArcherStrength, {60, 0, 0});
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    REQUIRE(effects.count() == 0);
    opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    REQUIRE(effects.count() == 3);
    CHECK(effects.effect(0).name == "GENFX1");
    CHECK(effects.effect(0).position == Vec3{10, 0, 0});
    CHECK(effects.effect(1).name == "GENFX2");
    CHECK(effects.effect(1).position == Vec3{20, 0, 0});
    CHECK(effects.effect(2).name == "GENFX1");
    CHECK(effects.effect(2).position == Vec3{30, 0, 0});
    opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    CHECK(effects.count() == 3);
    opponents.close();
}

TEST_CASE("the imp's archive lends the three birth bursts",
          "[level-opponents][enemy-births][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/IMP/ANIM.PS2").parent_path().parent_path().parent_path();
    constexpr s32 kImp = 23;
    test::FakeRenderDevice device;
    LevelWorld world;
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, 40}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kImp));
    for (s32 tier = 1; tier <= 3; ++tier) {
        EnemySpawn spawn;
        spawn.kind = kImp;
        spawn.tier = tier;
        spawn.placed = true;
        spawn.position = {10.0f * static_cast<f32>(tier), 0, 0};
        REQUIRE(enemies.spawn(spawn, {}));
    }
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    opponents.update(2, 1.0f / 30, players, {}, host, host, host);
    REQUIRE(effects.count() == 3);
    CHECK(effects.effect(0).name == "GENFX1");
    CHECK(effects.effect(1).name == "GENFX2");
    CHECK(effects.effect(2).name == "GENFX3");
    opponents.close();
}

} // namespace

TEST_CASE("the vermin generator's alpha-textured skull pile is blended by its alpha after "
          "the solids rather than cut by coverage",
          "[game][screens][opponents][generators][blended][assets]") {
    // SetItemGeo gives every item node the sort flag, and setPrimAlpha blends a sorted
    // alpha-textured item by its texture's alpha. Coverage instead turns the skull pile's
    // faint halo into an opaque plate (the Cavern's odd generator base).
    const auto root =
        test::assetOrSkip("LEVELS/LEVELB3/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("B3")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {}, 0);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& gens = opponents.generators();
    REQUIRE(gens.count() > 0);
    ItemArchive* vermin = opponents.enemies().archive(0);
    REQUIRE(vermin != nullptr);
    std::vector<const Texture*> verminTextures;
    for (u32 i = 0; i < vermin->textures.size(); ++i) {
        verminTextures.push_back(&vermin->textures.texture(device, i));
    }
    const auto ofVermin = [&](const Texture* texture) {
        return std::ranges::find(verminTextures, texture) != verminTextures.end();
    };
    device.draws.clear();
    gens.draw(device, Mat4{1}, world.lighting(), -1.0f, TreeModel::Pass::Opaque);
    const usize solids = device.draws.size();
    for (const auto& draw : device.draws) {
        CHECK(draw.state.alphaToCoverage);
        CHECK_FALSE(ofVermin(draw.texture));
    }
    device.draws.clear();
    gens.draw(device, Mat4{1}, world.lighting(), -1.0f, TreeModel::Pass::Blended);
    const usize blended = device.draws.size();
    REQUIRE(blended > 0);
    // Every alpha-textured body waits here (the other kinds' as well, their textures
    // opaque throughout); the vermin's pile is among them, its texture fading out.
    bool pile = false;
    for (const auto& draw : device.draws) {
        CHECK_FALSE(draw.state.alphaToCoverage);
        CHECK(draw.state.blend == BlendMode::Alpha);
        CHECK(draw.state.depthWrite);
        if (!ofVermin(draw.texture)) {
            continue;
        }
        pile = true;
        const auto* image = dynamic_cast<const test::FakeTexture*>(draw.texture);
        REQUIRE(image != nullptr);
        CHECK(image->pixels[3] == 0); // clear at its corner
    }
    CHECK(pile);
    device.draws.clear();
    gens.draw(device, Mat4{1}, world.lighting());
    CHECK(device.draws.size() == solids + blended); // the whole, in one pass
    opponents.close();
}

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("the level's opponents answer to its mechanics: the runs go in, the tuning and the "
          "drops come out",
          "[level-opponents][mechanics][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELH1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("H1")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 2> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0}, 0);
    players[1].actor.spawn(1, {}, nullptr, Vec3{0}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    MechanicCatalog offered;
    REQUIRE(offered.add(test::FakeMechanic::descriptor("fake")));
    MechanicsFacade mechanics;
    mechanics.open(&offered, {});
    test::FakeMechanic& fake = *test::FakeMechanic::made().back();
    opponents.setMechanics(&mechanics);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.settleBlasts = [] {};
    events.advanceLegend = [](f32) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.legend = [](const LegendEvent&) {};
    events.shake = [] {};
    events.help = [](s32, usize) { return false; };
    events.destroyedGenerator = [](s32) {};
    // Every seat's run reaches the mechanics each step, a departed one's marked so.
    players[1].streak.record(false);
    players[1].departed = true;
    opponents.update(1, 1.0f / 60, players, {}, host, host, host);
    CHECK(fake.steps == 1);
    CHECK(fake.seconds == 1.0f / 60);
    REQUIRE(fake.runsStepped.size() == 2);
    CHECK(fake.runsStepped[0].count == 0);
    CHECK_FALSE(fake.runsStepped[0].running);
    CHECK(fake.runsStepped[1].count == 1);
    CHECK(fake.runsStepped[1].running);
    CHECK(fake.runsStepped[1].departed);
    players[1].departed = false;
    // Their tuning may open the whole pool; it thins back to the level's cap once they no
    // longer do, the slots up to any body still standing past it kept in play.
    REQUIRE(opponents.enemies().most() < Enemies::kMost);
    fake.answers.tuning.wholePool = true;
    opponents.update(1, 1.0f / 60, players, {}, host, host, host);
    CHECK(opponents.enemies().most() == Enemies::kMost);
    fake.answers.tuning.wholePool = false;
    opponents.update(1, 1.0f / 60, players, {}, host, host, host);
    const Enemies& enemies = opponents.enemies();
    s32 standing = enemies.levelCap();
    for (s32 id = enemies.levelCap(); id < Enemies::kMost; ++id) {
        if (enemies.alive(id) || enemies.dying(id)) {
            standing = id + 1;
        }
    }
    CHECK(enemies.most() == standing);
    // A birth they mark stands among the living swarm the overlays are shown, and slain it
    // leaves what they say in a bag.
    fake.answers.traits = {.affinity = 2};
    fake.answers.drop = "POT_RED";
    REQUIRE(opponents.enemies().loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    REQUIRE(world.startPoint(0));
    spawn.position = world.startPoint(0)->position; // standing room, as the party's
    spawn.frenzied = true;
    spawn.priority = EnemySpawn::Priority::Visible; // the level's own swarm fills the pool
    const auto id = opponents.enemies().spawn(spawn, {});
    REQUIRE(id.has_value());
    REQUIRE(opponents.enemies().affinityOf(*id) == 2);
    const auto swarm = opponents.swarmBodies();
    const auto marked =
        std::ranges::find(swarm, opponents.enemies().instanceOf(*id), &SwarmBodyView::instance);
    REQUIRE(marked != swarm.end());
    CHECK(marked->affinity == 2);
    const usize bags = opponents.bagCount();
    fake.fallsSeen.clear();
    opponents.strikeEnemy(*id, 1.0e6f, 3, Vec3{0, 0, 1}, 0, players);
    REQUIRE_FALSE(opponents.enemies().alive(*id));
    opponents.update(1, 1.0f / 60, players, {}, host, host, host);
    const auto fall = std::ranges::find(fake.fallsSeen, 2, &BodyFall::affinity);
    REQUIRE(fall != fake.fallsSeen.end());
    CHECK(fall->killed);
    CHECK(fall->player == 0);
    CHECK(fall->kind == kGruntKind);
    CHECK(opponents.bagCount() >= bags); // the bag's artwork is optional; the reward is not
    opponents.close();
    mechanics.close();
}

} // namespace
