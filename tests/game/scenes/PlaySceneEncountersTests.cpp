#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <set>
#include <span>

#include "engine/assets/AnimationSet.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "PlaySceneFixture.h"
#include "game/app/Scenario.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyAnimator.h"
#include "game/enemies/EnemyKinds.h"
#include "game/level/LevelTriggers.h"
#include "game/players/PlayerControls.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"

TEST_CASE("fire shield flames composite after gates and deferred scenery",
          "[game][screens][fire-shield][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::FakeRenderDevice device;
    ItemArchive weapons;
    ItemArchive powerups;
    REQUIRE(weapons.load(root / "WEAPONS"));
    PowerupCompanion flame;
    flame.choose(device, PowerupCompanion::Kind::FireShield, powerups, &weapons);
    REQUIRE(flame.shown());
    std::set<std::vector<u8>> flamePixels;
    for (s32 tick = 0; tick < 90; ++tick) {
        flame.update(1.0f / 30, PlayerAnimator::Action::ShieldRun, false, false);
        device.draws.clear();
        flame.draw(device, Mat4{1}, Mat4{1}, {}, 1, nullptr);
        for (const auto& draw : device.draws) {
            const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
            REQUIRE(texture);
            flamePixels.insert(texture->pixels);
        }
    }
    REQUIRE_FALSE(flamePixels.empty());
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.progress().inventory.addPowerup(powerup::kArmor, armor::kFireArmor, 0, 120);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 tick = 0; tick < 600 && awaitingEntrance(scene); ++tick) {
        scene.update(1.0 / 30, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    PlayScene::Inputs walking{};
    walking[0].move = {{0, 1}, 1};
    for (s32 tick = 0; tick < 5; ++tick) {
        scene.update(1.0 / 30, walking);
    }
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::ShieldRun);
    device.draws.clear();
    scene.fixtures().gates().draw(device, Mat4{1}, {});
    std::set<const Texture*> gates;
    for (const auto& draw : device.draws) {
        gates.insert(draw.texture);
    }
    REQUIRE_FALSE(gates.empty());
    const auto camera = CameraFrame::of(scene.viewCamera());
    device.draws.clear();
    world.scene().drawDeferred(device, Mat4{1}, camera);
    std::set<const Texture*> scenery;
    for (const auto& draw : device.draws) {
        scenery.insert(draw.texture);
    }
    device.draws.clear();
    scene.render(device, makeScreenProjection(640, 448), 640, 448);
    std::optional<usize> firstFlame;
    std::optional<usize> lastGate;
    std::optional<usize> lastScenery;
    for (usize i = 0; i < device.draws.size(); ++i) {
        const auto& draw = device.draws[i];
        const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
        if (texture && flamePixels.contains(texture->pixels)) {
            if (!firstFlame) {
                firstFlame = i;
            }
            CHECK(draw.state.depthTest);
            CHECK_FALSE(draw.state.depthWrite);
        }
        if (gates.contains(draw.texture)) {
            lastGate = i;
        }
        if (scenery.contains(draw.texture)) {
            lastScenery = i;
        }
    }
    REQUIRE(firstFlame);
    REQUIRE(lastGate);
    REQUIRE(lastScenery);
    CHECK(*lastGate < *firstFlame);
    CHECK(*lastScenery < *firstFlame);
    scene.close();
}

TEST_CASE("fully unlocked character walks both tower wing gates in both directions",
          "[game][screens][tower-wings][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("PLAYERS/KNI/GRE/ANIM.PS2");
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/tower-fully-unlocked.json");
    auto party = scenario.partyMembers();

    for (auto& member : party) {
        member.save.progress().relics.gargoylePieces.fill(-1);
        for (usize realm = 1; realm < 8; ++realm) {
            member.save.progress().crystals[realm] = -1;
        }
    }
    const auto gate = GENERATE(usize{1997}, usize{2031});
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE(tower.load(device, root));
    REQUIRE(tower.layout().objects()[gate].name == (gate == 1997 ? "L1TRAPWEASYA" : "L1TRAPWMEDA"));
    const Mat4 closed = tower.scene().worldTransform(gate);
    const Vec3 center{closed[3]};
    const f32 outward = gate == 1997 ? 1.0f : -1.0f;
    const Vec3 direction = glm::normalize(Vec3{closed * Vec4{outward, 0, 0, 0}});
    const auto floor = tower.collision().floorAt(center, 0, 20);
    REQUIRE(floor);
    const Vec3 threshold{center.x, floor->y, center.z};

    CHECK(glm::distance(tower.collision().resolveWalls(threshold, PlayerActor::kDefaultWidth * 0.5f,
                                                       floor->y + PlayerActor::kFootClearance,
                                                       floor->y + PlayerActor::kDefaultHeight -
                                                           PlayerActor::kFootClearance),
                        threshold) > 0.5f);
    Vec3 start = center - direction * 6.0f;
    const auto startFloor = tower.collision().floorAt(start, 0, 20);
    REQUIRE(startFloor);
    start.y = startFloor->y;
    const GameConfig config;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    PlayOptions options;
    options.welcome = false;
    options.position = start;
    PlayScene scene;
    REQUIRE(scene.open(device, context, tower, party, options));
    REQUIRE(tower.triggers().opened(static_cast<s32>(gate)));
    for (s32 tick = 0; tick < 180; ++tick) {
        scene.update(1.0 / 30, {});
    }

    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE_FALSE(scene.dialogue().look());
    REQUIRE(scene.canPause(0));
    for (const f32 sign : {1.0f, -1.0f}) {
        for (s32 tick = 0;
             tick < 90 && glm::dot(scene.actor(0)->position() - center, direction) * sign < 6;
             ++tick) {
            const f32 heading =
                std::atan2(direction.x * sign, direction.z * sign) - scene.viewCamera().yaw;
            PlayScene::Inputs input{};
            input[0].move = MoveInput{Vec2{std::sin(heading), std::cos(heading)}, 1};
            scene.update(1.0 / 30, input);
        }
        const Vec3 position = scene.actor(0)->position();
        CAPTURE(gate, sign, position.x, position.y, position.z);
        CHECK(glm::dot(position - center, direction) * sign >= 6);
        REQUIRE(tower.triggers().opened(static_cast<s32>(gate)));
    }
    scene.close();
}

TEST_CASE("the swamp's lizards play their whole entrance in the scene before walking off",
          "[game][screens][forest-entrance][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELD1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/LIZ/ANIM.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("D1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 400;
    const std::vector<PartyMember> party{PartyMember{0, save}};

    const Vec3 generator{43.0f, 12.6f, -16.8f};
    std::optional<Vec3> ground;
    for (s32 d = 0; d < 8 && !ground.has_value(); ++d) {
        const f32 angle = static_cast<f32>(d) * kScenePi / 4.0f;
        const Vec3 spot = generator + Vec3{12.0f * std::sin(angle), 0.0f, 12.0f * std::cos(angle)};
        const auto floor = world.collision().floorAt(spot, 4.0f, 4.0f);
        if (floor.has_value() && std::abs(floor->y - generator.y) < 1.5f &&
            !world.collision().wallBetween(generator + Vec3{0, 2, 0}, spot + Vec3{0, 2, 0}, 1.5f)) {
            ground = Vec3{spot.x, floor->y, spot.z};
        }
    }
    REQUIRE(ground.has_value());
    PlayOptions options;
    options.welcome = false;
    options.position = *ground;
    options.yaw = std::atan2(generator.x - ground->x, generator.z - ground->z);
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.enemies().kindLoaded(10));
    std::array<u64, Enemies::kMost> seen{};
    const auto scan = [&](bool wantNew) -> std::optional<s32> {
        for (s32 id = 0; id < Enemies::kMost; ++id) {
            const auto now = scene.enemies().observe(id);
            if (now.has_value() && now->instance != seen[static_cast<usize>(id)]) {
                seen[static_cast<usize>(id)] = now->instance;
                if (wantNew && scene.enemies().bred(id) && scene.enemies().kindOf(id) == 10) {
                    return id;
                }
            }
        }
        return std::nullopt;
    };
    (void)scan(false);

    std::optional<s32> born;
    std::vector<s32> actions;
    std::vector<f32> playerFrames;
    std::vector<u32> sequences;
    for (s32 i = 0; i < 3600; ++i) {
        scene.update(1.0 / 60.0, still);
        if (!born.has_value()) {
            born = scan(true);
            if (!born.has_value()) {
                continue;
            }
        }
        const EnemyAnimator* animator = scene.enemies().animatorOf(*born);
        REQUIRE(animator != nullptr);
        actions.push_back(static_cast<s32>(animator->action()));
        playerFrames.push_back(animator->player().frame());
        sequences.push_back(animator->player().sequence());
        if (animator->action() != EnemyAction::Start) {
            break;
        }
    }
    CAPTURE(actions, playerFrames, sequences);
    REQUIRE(born.has_value());
    const TreeInfo* tree = test::OpponentsSeam(scene).loadAppearance({10, 1, 0, false});
    REQUIRE(tree != nullptr);
    const auto entrance = tree->findSequence("START");
    REQUIRE(entrance.has_value());

    CHECK(actions.size() >= 38);
    CHECK(actions.size() <= 44);
    const auto entering = std::span(sequences).first(sequences.size() - 1);
    const auto advancing = std::span(playerFrames).first(playerFrames.size() - 1);
    CHECK(std::ranges::all_of(entering, [&](u32 s) { return s == *entrance; }));
    CHECK(std::ranges::is_sorted(advancing));
    CHECK(advancing.back() > advancing.front() + 15.0f);
    CHECK(actions.back() == static_cast<s32>(EnemyAction::Walk));
    scene.close();
}

TEST_CASE("the lich comes for a party that waits by the crypt's gate",
          "[game][screens][lich-gate][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::assetOrSkip("CRITTER/LICH.WAD");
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
    save.name = "AB";
    save.progress().health = 9999;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.bosses().present());
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }

    test::OpponentsSeam(scene).wakeBoss();
    for (s32 i = 0; i < 60 * 12; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.bossView()->awake);

    const f32 left = GENERATE(1.0f, 0.5f, 0.2f);
    CAPTURE(left);
    if (left < 1.0f) {
        EnemyHit hit;
        hit.damage = scene.bossView()->maxHealth * (1.0f - left);
        test::OpponentsSeam(scene).hurtBoss(hit);
    }
    std::vector<std::string> moves;
    s32 attacks = 0;
    for (s32 i = 0; i < 60 * 60; ++i) {
        scene.update(1.0 / 60.0, still);
        const std::string move{scene.bosses().moveName()};
        if (moves.empty() || !moves.back().starts_with(move + " ")) {
            const f32 apart =
                scene.bosses().position() != nullptr
                    ? glm::distance(*scene.bosses().position(), scene.actor(0)->position())
                    : -1.0f;
            moves.push_back(std::format("{} @{}s d{:.0f}", move, i / 60, apart));
            attacks += move.starts_with("AXE") || move.starts_with("SPIKE") || move == "CHAIN" ||
                               move == "STOMP" || move == "HEADTOSS" || move == "HEADTOSS2" ||
                               move == "CHARGE" || move == "SPIT" || move == "CRACK" ||
                               move == "HANDGRAB" || move == "GRAB"
                           ? 1
                           : 0;
        }
    }

    CAPTURE(moves, scene.actor(0)->position());
    CHECK(attacks >= 3);
    scene.close();
}

TEST_CASE("a level opened for the console's party count places the enemies that party meets",
          "[game][screens][party-count][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG3/WORLDS.PS2");
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("G3");
    REQUIRE(level);
    test::FakeRenderDevice device;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    const std::array party{PartyMember{0, CharacterSave{}}};
    const auto generals = [&](std::optional<s32> count) {
        LevelWorld world;
        REQUIRE(world.load(device, root, *level));
        PlayOptions options;
        options.welcome = false;
        options.partyCount = count;
        PlayScene scene;
        REQUIRE(scene.open(device, context, world, party, options));
        return std::ranges::count(scene.opponents().placements().roster(), kGeneralEnemyKind,
                                  &PlacedEnemies::Placement::kind);
    };

    CHECK(generals(std::nullopt) == 2);
    CHECK(generals(4) == 8);
}

TEST_CASE("auto aim off keeps a standing throw on the player's facing",
          "[game][screens][auto-aim][combat-settings][assets]") {
    const bool enabled = GENERATE(true, false);
    const bool cursor = GENERATE(true, false);
    CAPTURE(enabled, cursor);
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("G1");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AIM";
    save.progress().inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0, -1);
    constexpr s32 kPlayer = 2;
    const std::array party{PartyMember{kPlayer, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{18.8f, 0.2f, 0.7f};
    options.yaw = std::numbers::pi_v<f32> * 0.5f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 frame = 0; frame < 400 && awaitingEntrance(scene); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));

    REQUIRE(config.combat.autoAim);
    config.combat.autoAim = enabled;
    REQUIRE(scene.actor(kPlayer));
    const auto& actor = *scene.actor(kPlayer);
    const f32 facing = actor.yaw();

    const f32 aside = facing - 0.4f;
    const Vec3 goal = actor.position() + Vec3{10.0f * std::sin(aside), 0, 10.0f * std::cos(aside)};
    REQUIRE(world.collision().floorAt(goal, 0.5f, 0.5f));
    const auto& enemies = scene.enemies();
    REQUIRE(test::OpponentsSeam(scene).loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = goal;
    spawn.direction = Vec3{-1, 0, 0};
    const auto enemy = test::OpponentsSeam(scene).spawnEnemy(spawn, {});
    REQUIRE(enemy);
    REQUIRE(scene.combat().missiles().count() == 0);
    for (s32 frame = 0; frame < 90 && scene.combat().missiles().count() == 0; ++frame) {
        PlayScene::Inputs input{};
        input[kPlayer].attack = true;
        if (cursor) {
            input[kPlayer].aimDirection = Vec3{std::sin(facing), 0, std::cos(facing)};
        }
        REQUIRE(scene.update(1.0 / 60.0, input) == PlayOutcome::Running);
    }
    REQUIRE(scene.combat().missiles().count() >= 1);
    const Vec3 velocity = scene.combat().missiles().missile(0).velocity;
    const Vec3 toward = enemies.positionOf(*enemy) - actor.position();
    const f32 shotYaw = std::atan2(velocity.x, velocity.z);
    const f32 targetYaw = std::atan2(toward.x, toward.z);
    CAPTURE(facing, shotYaw, targetYaw, actor.yaw());
    if (enabled && !cursor) {
        CHECK(std::abs(shotYaw - targetYaw) < 0.1f);
        CHECK(std::abs(actor.yaw() - targetYaw) < 0.1f);
    } else {
        CHECK(std::abs(shotYaw - facing) < 0.05f);
        CHECK(actor.yaw() == Approx(facing));
    }
    scene.close();
}
