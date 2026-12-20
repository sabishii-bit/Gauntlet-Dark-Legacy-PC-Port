#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>

#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/math/Math.h"
#include "engine/ui/Canvas.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "PlaySceneFixture.h"
#include "game/app/Scenario.h"
#include "game/characters/Party.h"
#include "game/combat/DamageTypes.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyAnimator.h"
#include "game/enemies/EnemyKinds.h"
#include "game/hud/ChallengeHud.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelTriggers.h"
#include "game/players/PlayerControls.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

TEST_CASE("a closed play scene has no per-player state", "[game][screens]") {
    PlayScene scene;
    for (const s32 player : {-1, 0, 1, 2, 3, 4}) {
        REQUIRE(scene.actor(player) == nullptr);
        REQUIRE(scene.animator(player) == nullptr);
        REQUIRE(scene.roster().turboMeter(player) == nullptr);
        REQUIRE_FALSE(scene.roster().fallen(player));
        REQUIRE_FALSE(scene.roster().weaponHeld(player));
        REQUIRE_FALSE(scene.roster().seatFigureDirectory(player).has_value());
    }
    REQUIRE_FALSE(scene.memberFigureDirectory(usize{0}).has_value());
    REQUIRE(scene.party().empty());
    scene.close();
    scene.close();
    REQUIRE(scene.roster().empty());
}

TEST_CASE("D1 bridge occupancy follows living enemy support and replays its death release",
          "[game][screens][bridge-occupants][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELD1/WORLDS.PS2");
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("D1");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    const std::array party{PartyMember{0, CharacterSave{}}, PartyMember{1, CharacterSave{}}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 frame = 0; frame < 600 && awaitingEntrance(scene); ++frame) {
        REQUIRE(scene.update(1.0 / 60, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));

    s32 target = -1;
    std::optional<FloorHit> support;
    for (usize i = 0; i < world.triggers().size() && !support; ++i) {
        const auto trigger = world.triggers().trigger(i);
        if (!trigger.enabled || trigger.chained || trigger.target < 0 || trigger.minPlayers != 1 ||
            !LevelTrigger::momentaryFade(trigger.kind)) {
            continue;
        }
        const std::array button{
            TriggerVisitor{.position = trigger.spot, .party = 0},
            TriggerVisitor{.position = trigger.spot + Vec3{1000, 0, 0}, .party = 1}};
        world.updateTriggers(1, button);
        REQUIRE(world.triggers().opened(trigger.target));
        const Vec3 origin{world.scene().worldTransform(static_cast<usize>(trigger.target))[3]};
        for (s32 x = -12; x <= 12 && !support; x += 2) {
            for (s32 z = -12; z <= 12 && !support; z += 2) {
                const Vec3 point = origin + Vec3{static_cast<f32>(x), 0, static_cast<f32>(z)};
                const auto floor = world.collision().floorAt(point, 10, 20);
                if (floor && floor->object == trigger.target) {
                    support = floor;
                    target = trigger.target;
                }
            }
        }
    }
    REQUIRE(support);
    CAPTURE(target, support->point.x, support->point.y, support->point.z);
    const auto& enemies = scene.enemies();
    REQUIRE(test::OpponentsSeam(scene).loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kStandCastWay;
    spawn.position = support->point;
    spawn.placed = true;
    const auto enemy = test::OpponentsSeam(scene).spawnEnemy(spawn, {});
    REQUIRE(enemy);
    REQUIRE(enemies.alive(*enemy));

    REQUIRE_FALSE(world.collision().objectTransform(target));
    REQUIRE(enemies.floorOf(*enemy) == -1);
    const auto contact = world.collision().floorAt(enemies.positionOf(*enemy), 0.1f, 0.1f);
    REQUIRE(contact);
    REQUIRE(contact->object == target);
    REQUIRE(scene.update(1.0 / 60, {}) == PlayOutcome::Running);
    CHECK(world.triggers().opened(target));
    CHECK(world.collision().solid(target));
    CHECK(world.triggers().alphaOf(target) == 1);
    PlayScene::LocalSnapshot beforeDeath;
    REQUIRE(scene.saveLocal(beforeDeath));
    const auto release = [&] {
        test::OpponentsSeam(scene).hurtEnemy(
            *enemy, EnemyHit{.damage = 100000, .player = 0, .where = std::nullopt});
        REQUIRE_FALSE(enemies.alive(*enemy));

        const auto corpseFloor = world.collision().floorAt(enemies.positionOf(*enemy), 0.1f, 0.1f);
        REQUIRE(corpseFloor);
        REQUIRE(corpseFloor->object == target);
        REQUIRE(scene.update(1.0 / 60, {}) == PlayOutcome::Running);
        CHECK_FALSE(world.triggers().opened(target));
        CHECK_FALSE(world.collision().solid(target));
        return scene.nativeAgreementDigest();
    };
    const auto expected = release();
    REQUIRE(expected);
    REQUIRE(scene.restoreLocal(beforeDeath));
    REQUIRE(enemies.alive(*enemy));
    CHECK(release() == expected);
    scene.close();
}

TEST_CASE("G2 gold pad wakes Death at the native item-contact reach",
          "[game][screens][g2-death-gold][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG2/WORLDS.PS2");
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("G2");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    const auto triggerOf = [&](s32 instance) {
        for (usize i = 0; i < world.triggers().size(); ++i) {
            if (world.triggers().trigger(i).instance == instance) {
                return i;
            }
        }
        FAIL("missing native G2 Death trigger");
        return usize{0};
    };
    const usize pad = triggerOf(60);
    const usize wake = triggerOf(61);
    const auto& marker = world.triggers().trigger(pad);
    REQUIRE(marker.next == static_cast<s32>(wake));
    REQUIRE((world.triggers().trigger(wake).flags & LevelTrigger::kWakesStatue) != 0);
    REQUIRE(marker.radius == Approx(0.7f));

    f32 offset = 1.8f;
    bool wakes = true;
    SECTION("inside the authored pad") {}
    SECTION("the gold's outer rim legitimately lies outside its smaller pad") {
        offset = -2.6f;
        wakes = false;
    }
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    PlayOptions options;
    options.welcome = false;
    options.position = marker.spot + Vec3{0, 0, offset};
    PlayScene scene;
    const std::array party{PartyMember{0, CharacterSave{}}};
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.actor(0));
    REQUIRE(scene.actor(0)->reach() == Approx(1.5f));

    for (s32 frame = 0; frame < 400 && awaitingEntrance(scene); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    for (s32 frame = 0; frame < 3; ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    CAPTURE(scene.actor(0)->position().x, scene.actor(0)->position().y,
            scene.actor(0)->position().z);
    CHECK(world.triggers().trigger(pad).fired == wakes);
    CHECK(world.triggers().trigger(wake).fired == wakes);
    usize gold = world.placedItems().size();
    for (usize i = 0; i < world.placedItems().size(); ++i) {
        const auto& item = world.placedItems().item(i);
        if (item.instance == 393) {
            gold = i;
        }
    }
    REQUIRE(gold < world.placedItems().size());
    const auto& treasure = world.placedItems().item(gold);
    CAPTURE(treasure.position.x, treasure.position.y, treasure.position.z, treasure.radius,
            treasure.height, treasure.visible, treasure.carried, treasure.contained);
    CHECK(treasure.taken);
    bool death = false;
    for (s32 frame = 0; frame < 180 && !death; ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
        for (const auto& target : scene.enemies().targets()) {
            death |= scene.enemies().kindOf(target.id) == kDeathKind;
        }
    }
    CHECK(death == wakes);
}

TEST_CASE("gameplay status panels retain the fitted card size across window shapes",
          "[game][screens][hud-viewport][assets]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = unpackedRoot();
    PlayScene scene;
    const std::array party{PartyMember{3, CharacterSave{}}};
    PlayOptions options;
    options.welcome = false;
    REQUIRE(scene.open(device, context, world, party, options));
    for (const Vec2 extent :
         {Vec2{640, 448}, Vec2{1920, 1080}, Vec2{2560, 1080}, Vec2{800, 1200}}) {
        CAPTURE(extent.x, extent.y);
        device.draws.clear();
        const auto projection = makeLetterboxProjection(640, 448, extent.x, extent.y);
        const auto fitted = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
        const f32 fittedWidth = std::min(extent.x, extent.y * 640.0f / 448.0f);
        const f32 fittedHeight = std::min(extent.y, extent.x * 448.0f / 640.0f);
        scene.render(device, projection, 640, 448);
        std::array<bool, 4> found{};
        for (const auto& draw : device.draws) {
            if (draw.vertices.size() != 6) {
                continue;
            }
            const Vec2 minimum = test::minCorner(draw);
            const Vec2 maximum = test::maxCorner(draw);
            for (usize lane = 0; lane < found.size(); ++lane) {
                const auto x = static_cast<f32>(lane) * 128.0f;
                if (minimum != Vec2{x, 320} || maximum != Vec2{x + 128, 384}) {
                    continue;
                }
                found[lane] = true;
                CHECK(draw.transform == fitted);
                const Vec4 bottomLeft = draw.transform * Vec4{x, 384, 0, 1};
                const Vec4 bottomRight = draw.transform * Vec4{x + 128, 384, 0, 1};
                const Vec4 topLeft = draw.transform * Vec4{x, 320, 0, 1};

                CHECK((bottomRight.x - bottomLeft.x) * extent.x / 2 == Approx(fittedWidth / 4));
                CHECK((bottomLeft.y - topLeft.y) * extent.y / 2 == Approx(fittedHeight / 6));
                CHECK(bottomLeft.x == Approx((fitted * Vec4{x, 384, 0, 1}).x));
                CHECK(bottomLeft.y == Approx(fittedHeight / extent.y));
            }
        }
        CHECK(std::ranges::all_of(found, [](bool present) { return present; }));
    }
}

TEST_CASE("the native compass follows its preference and is hidden behind options",
          "[game][screens][compass][assets]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = unpackedRoot();
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, CharacterSave{}}};
    PlayOptions options;
    options.welcome = false;
    REQUIRE(scene.open(device, context, world, party, options));
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    const auto drawCount = [&](bool optionsOpen) {
        device.draws.clear();
        scene.render(device, projection, 640, 448, optionsOpen);
        return device.draws.size();
    };
    drawCount(false);
    const auto disabled = drawCount(false);
    config.camera.compass = true;
    CHECK(drawCount(false) > disabled);
    CHECK(drawCount(true) == disabled);
    config.camera.compass = false;
    CHECK(drawCount(false) == disabled);

    scene.update(1.0 / 60.0, {});
    device.draws.clear();
    scene.render(device, projection, 640, 448, true, 0.0f);
    const auto paused = device.draws;
    REQUIRE_FALSE(paused.empty());
    for (const f32 alpha : {0.25f, 0.75f, 1.0f, 0.0f}) {
        device.draws.clear();
        scene.render(device, projection, 640, 448, true, alpha);
        REQUIRE(device.draws.size() == paused.size());
        for (usize draw = 0; draw < paused.size(); ++draw) {
            CHECK(device.draws[draw].transform == paused[draw].transform);
            REQUIRE(device.draws[draw].vertices.size() == paused[draw].vertices.size());
            for (usize vertex = 0; vertex < paused[draw].vertices.size(); ++vertex) {
                CHECK(device.draws[draw].vertices[vertex].position ==
                      paused[draw].vertices[vertex].position);
            }
        }
    }

    config.camera.compass = true;
    const auto shown = drawCount(false);
    REQUIRE(shown > disabled);
    scene.setMenuOver(true);
    CHECK(scene.overlay().menuOver());
    CHECK(drawCount(false) < shown);
    const auto blended = [&](f32 alpha) {
        device.draws.clear();
        scene.render(device, projection, 640, 448, false, alpha);
        return device.draws;
    };
    const auto early = blended(0.0f);
    const auto late = blended(1.0f);
    bool moved = early.size() != late.size();
    for (usize draw = 0; !moved && draw < early.size(); ++draw) {
        moved = early[draw].transform != late[draw].transform ||
                early[draw].vertices.size() != late[draw].vertices.size();
        for (usize vertex = 0; !moved && vertex < early[draw].vertices.size(); ++vertex) {
            moved = early[draw].vertices[vertex].position != late[draw].vertices[vertex].position;
        }
    }
    CHECK(moved);
    scene.setMenuOver(false);
    CHECK(drawCount(false) == shown);
}

TEST_CASE("Stop Time draws the native hourglass and retains its total across scene reopenings",
          "[game][screens][stop-time-hud][assets]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = unpackedRoot();
    f32 sharedTotal = 60;
    CharacterSave save;
    save.progress().inventory.addPowerup(powerup::kSpecial, powerup::kStopTime, 0, 20);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    for (s32 visit = 0; visit < 2; ++visit) {
        CAPTURE(visit);
        REQUIRE(
            scene.open(device, context, world, party, options, {.stopTimeTotal = &sharedTotal}));
        const auto timer = world.powerups().textures.find("TIMER");
        const auto sand = world.powerups().textures.find("TIMER_SAND");
        REQUIRE(timer);
        REQUIRE(sand);
        const Texture* frame = &world.powerups().textures.texture(device, *timer);
        const Texture* grains = &world.powerups().textures.texture(device, *sand);
        device.draws.clear();
        scene.render(device, makeLetterboxProjection(640, 448, 640, 448), 640, 448);
        CHECK(std::ranges::any_of(device.draws, [frame](const test::RecordedDraw& draw) {
            return draw.texture == frame;
        }));
        const auto found = std::ranges::find_if(
            device.draws, [grains](const auto& draw) { return draw.texture == grains; });
        REQUIRE(found != device.draws.end());
        REQUIRE(found->vertices.size() == 12);
        const auto expected = ChallengeHud::sand(20, 60);
        CHECK(found->vertices[0].position.y == expected.upper.y);
        CHECK(found->vertices[6].position.y == expected.lower.y);
        scene.close();
        CHECK(sharedTotal == 60);
    }
}

TEST_CASE("a rendered tower camera directs a real player's cursor facing after arrival",
          "[controls][cursor][assets]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = unpackedRoot();
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, CharacterSave{}}};
    PlayOptions options;
    options.welcome = false;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 tick = 0; tick < 240; ++tick) {
        scene.update(1.0 / 60.0, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE(scene.actor(0) != nullptr);
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    scene.render(device, projection, 640, 448);
    const Vec3 origin = scene.actor(0)->position();
    const Vec3 target = origin + Vec3{2, 0, 2};
    const auto clip =
        scene.viewCamera().clipTransform(config.horizontalFovRadians(), 640, 448, projection);
    const Vec4 projected = clip * Vec4{target, 1};
    const Vec2 pointer = (Vec2{projected} / projected.w + Vec2{1}) * 0.5f;
    const auto aim = scene.cursorAim(pointer, origin);
    REQUIRE(aim);
    CHECK(glm::distance(*aim, glm::normalize(target - origin)) == Approx(0).margin(0.001));
    PlayScene::Inputs inputs;
    inputs[0].aimDirection = aim;
    scene.update(1.0 / 60.0, inputs);
    CHECK(scene.actor(0)->yaw() == Approx(std::atan2(aim->x, aim->z)).margin(0.001));
    scene.close();
    CHECK_FALSE(scene.cursorAim(pointer, origin));
}

TEST_CASE("optional bloom and depth of field run after the world and before the HUD",
          "[bloom][dof][ambient-occlusion][assets]") {
    test::FakeRenderDevice device;
    LevelWorld world;
    GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = unpackedRoot();
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, CharacterSave{}},
                                         PartyMember{1, CharacterSave{}}};
    PlayOptions options;
    options.welcome = false;
    REQUIRE(scene.open(device, context, world, party, options));
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    scene.render(device, projection, 640, 448);
    CHECK(device.depthOfFieldDrawOffsets.empty());
    CHECK(device.bloomDrawOffsets.empty());
    CHECK(device.ambientOcclusionDrawOffsets.empty());
    config.display.bloom = true;
    scene.render(device, projection, 640, 448);
    REQUIRE(device.bloomDrawOffsets.size() == 1);
    CHECK(device.bloomDrawOffsets.front() < device.draws.size());
    CHECK(device.depthOfFieldDrawOffsets.empty());
    device.bloomDrawOffsets.clear();
    config.display.depthOfField = true;
    config.display.ambientOcclusion = true;
    config.camera.compass = true;
    device.draws.clear();
    scene.render(device, projection, 640, 448);
    REQUIRE(device.depthOfFieldDrawOffsets.size() == 1);
    const auto split = device.depthOfFieldDrawOffsets.front();
    REQUIRE(device.ambientOcclusionDrawOffsets.size() == 1);
    CHECK(device.ambientOcclusionDrawOffsets.front() > 0);
    CHECK(device.ambientOcclusionDrawOffsets.front() < split);
    REQUIRE(device.bloomDrawOffsets.size() == 1);
    CHECK(device.bloomDrawOffsets.front() == split);
    CHECK(split > 0);
    CHECK(split < device.draws.size());
    const auto& blur = device.depthOfFieldSettings.front();
    const auto camera = scene.viewCamera();
    const auto clip = camera.clipTransform(config.horizontalFovRadians(), 640, 448, projection);
    CHECK(device.ambientOcclusionSettings.front().clipToView == camera.view() * glm::inverse(clip));
    for (s32 player = 0; player < 2; ++player) {
        const auto* actor = scene.actor(player);
        REQUIRE(actor != nullptr);
        const Vec4 at = clip * Vec4{actor->position(), 1};
        const auto distance = blur.viewDistance(Vec2{at} / at.w * 0.5f + Vec2{0.5f}, at.z / at.w);
        CHECK(blur.blurFraction(distance) == 0);
    }
    config.display.depthOfField = false;
    config.display.bloom = false;
    config.display.ambientOcclusion = false;
    scene.render(device, projection, 640, 448);
    CHECK(device.depthOfFieldDrawOffsets.size() == 1);
    CHECK(device.bloomDrawOffsets.size() == 1);
    CHECK(device.ambientOcclusionDrawOffsets.size() == 1);
}

TEST_CASE("Temple switch cutscene carries its chest and enemy continuously",
          "[game][screens][chest-platform][enemy-platform][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2");
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("E1")));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    PlayOptions options;
    options.welcome = false;
    CharacterSave save;
    save.name = "TEST";
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save, 3}};
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 frame = 0; frame < 600 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / 60, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));

    usize index = 0;
    while (index < scene.fixtures().chests().size() &&
           scene.fixtures().chests().chest(index).instance != 147) {
        ++index;
    }
    REQUIRE(index < scene.fixtures().chests().size());
    const auto& chest = scene.fixtures().chests().chest(index);
    REQUIRE(chest.floor);
    const Vec3 initial = chest.figure.position();
    const auto& enemies = scene.enemies();
    REQUIRE(test::OpponentsSeam(scene).loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = initial - Vec3{0, ItemFigure::kFloorLift, 0};
    const auto enemy = test::OpponentsSeam(scene).spawnEnemy(spawn, {});
    REQUIRE(enemy);
    const auto placement = world.collision().objectTransform(chest.floor->object);
    REQUIRE(placement);
    const Vec3 local{glm::inverse(*placement) * Vec4{enemies.positionOf(*enemy), 1}};
    bool activated = false;
    for (usize i = 0; i < world.triggers().size(); ++i) {
        const auto& trigger = world.triggers().trigger(i);
        if (trigger.target == chest.floor->object) {
            usize rootTrigger = i;
            for (usize guard = 0; guard < world.triggers().size(); ++guard) {
                bool foundParent = false;
                for (usize parent = 0; parent < world.triggers().size(); ++parent) {
                    if (world.triggers().trigger(parent).next == static_cast<s32>(rootTrigger)) {
                        rootTrigger = parent;
                        foundParent = true;
                        break;
                    }
                }
                if (!foundParent) {
                    break;
                }
            }
            const auto& start = world.triggers().trigger(rootTrigger);
            const std::array visitors{TriggerVisitor{.position = start.spot}};
            world.updateTriggers(1.0f / 60, visitors);
            activated = true;
        }
    }
    REQUIRE(activated);

    scene.update(1.0 / 60, {});
    REQUIRE(scene.travel().switchCutscene().active());
    const auto stun = enemies.stunTicksOf(*enemy);
    const auto action = enemies.animatorOf(*enemy)->action();
    usize descendingFrames = 0;
    for (s32 frame = 0; frame < 600 && scene.travel().switchCutscene().active(); ++frame) {
        scene.update(1.0 / 60, {});
        const auto support = world.collision().objectTransform(chest.floor->object);
        REQUIRE(support);
        const Vec3 expected{(*support * chest.floor->local)[3]};
        CHECK(glm::distance(chest.figure.position(), expected) < 0.001f);
        CHECK(glm::distance(chest.box.centre, expected) < 0.001f);
        CHECK(glm::distance(enemies.positionOf(*enemy), Vec3{*support * Vec4{local, 1}}) < 0.001f);
        CHECK(enemies.stunTicksOf(*enemy) == stun);
        CHECK(enemies.animatorOf(*enemy)->action() == action);
        descendingFrames += expected.y < initial.y - 1 ? 1 : 0;
    }
    CHECK_FALSE(scene.travel().switchCutscene().active());
    CHECK(descendingFrames > 30);
}

TEST_CASE("Temple organist remains audible over three loops in the scenario scene",
          "[game][screens][organist-loop][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto ref = catalog.byName("E1");
    REQUIRE(ref);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *ref));
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.sounds = &sounds;
    context.unpackedRoot = root;
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-e1-organist.json");
    auto options = scenario.tower;
    const auto floor = world.collision().floorAt(*options.position, 100, 100);
    REQUIRE(floor);
    CAPTURE(floor->y);
    options.position->y = floor->y;
    auto party = scenario.partyMembers();

    for (auto& member : party) {
        member.save.progress().inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0, -1);
    }
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    usize organ = scene.audio().ambience().size();
    for (usize i = 0; i < scene.audio().ambience().size(); ++i) {
        const auto& emitter = scene.audio().ambience().emitter(i);
        if (emitter.bank->entry(emitter.sound).name == "S_ORGANIST") {
            organ = i;
        }
    }
    REQUIRE(organ < scene.audio().ambience().size());
    REQUIRE(scene.audio().ambience().emitter(organ).parent == 667);
    std::array<f32, 3200> output{};
    f32 peak = 0;
    const auto listenFor = [&](s32 seconds) {
        for (s32 frame = 0; frame < seconds * 30; ++frame) {
            REQUIRE(scene.update(1.0 / 30, {}) == PlayOutcome::Running);
            sounds.update();
            mixer.mix(output);
            for (const auto sample : output) {
                peak = std::max(peak, std::abs(sample));
            }
            if (frame % 150 == 149) {
                CAPTURE(frame, scene.actor(0)->position().x, scene.actor(0)->position().y,
                        scene.actor(0)->position().z);
                REQUIRE(scene.audio().ambience().emitter(organ).loudness > 0);
                CHECK(world.triggers().opened(663));
                CHECK(world.triggers().opened(667));
                REQUIRE(sounds.isPlaying(scene.audio().ambience().emitter(organ).handle));
                CHECK(peak > 0.01f);
                peak = 0;
            }
        }
    };
    listenFor(80);
    CHECK_FALSE(scene.roster().fallen(0));
    scene.close();
}

TEST_CASE("normal attack input emits visible weapon and amulet streaks on successive shots",
          "[game][screens][super-shot-scene][weapon-streak-scene][assets]") {
    const u32 weapon = GENERATE(0U, damage::kFire, damage::kElectric, damage::kLight, damage::kAcid,
                                damage::kSuperShot);
    CAPTURE(weapon);
    const auto root = unpackedRoot();
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-g1-healing-knight.json");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto ref = catalog.byName(scenario.level);
    REQUIRE(ref);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *ref));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &catalog;
    context.unpackedRoot = root;
    PlayScene scene;
    auto party = scenario.partyMembers();
    auto& inventory = party.front().save.progress().inventory;
    inventory.powerups = {};
    if (weapon != 0) {
        inventory.addPowerup(powerup::kWeapon, weapon, 30, -1);
    }

    PlayOptions options = scenario.tower;
    options.yaw = world.startPoint(0)->rotation.y + kScenePi;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 shot = 0; shot < 2; ++shot) {
        for (s32 tick = 0; tick < 120; ++tick) {
            REQUIRE(scene.update(1.0 / 30, {}) == PlayOutcome::Running);
        }
        REQUIRE(scene.combat().missiles().count() == 0);
        for (s32 tick = 0; tick < 90 && scene.combat().missiles().count() == 0; ++tick) {
            PlayScene::Inputs input{};
            input[0].attack = true;
            input[0].attackPressed = tick == 0;
            REQUIRE(scene.update(1.0 / 30, input) == PlayOutcome::Running);
        }
        REQUIRE(scene.combat().missiles().count() > 0);
        const auto& missile = scene.combat().missiles().missile(0);
        CHECK((missile.flags & (damage::kSuperShot | damage::kElementMask)) == weapon);
        if (weapon > 0 && weapon <= damage::kAcid) {
            REQUIRE(missile.rider != 0);
        }
        REQUIRE(missile.streak.texture != nullptr);
        device.draws.clear();
        scene.render(device, makeScreenProjection(640, 448), 640, 448);
        bool visible = false;
        for (const auto& draw : device.draws) {
            if (draw.texture != missile.streak.texture) {
                continue;
            }
            REQUIRE(draw.vertices.size() == 6);
            CHECK(draw.vertices.front().color.a == 190);
            CHECK(draw.vertices.front().color == (weapon == damage::kSuperShot
                                                      ? Color::rgba(255, 255, 255, 190)
                                                      : Color::rgba(0, 255, 0, 190)));
            CHECK(draw.state.depthTest);
            visible =
                glm::length(glm::cross(draw.vertices[1].position - draw.vertices[0].position,
                                       draw.vertices[2].position - draw.vertices[0].position)) > 0;
        }
        REQUIRE(visible);
    }
    scene.close();
}

TEST_CASE("Temple floor pickups can be switched off through mapped D-pad presses",
          "[game][screens][temple-selector][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("PLAYERS/JES/GRE/ANIM.PS2");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto ref = catalog.byName("E1");
    REQUIRE(ref.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *ref));
    REQUIRE(world.startPoint(0) != nullptr);
    GameConfig config;
    REQUIRE(config.loadFile(test::dataDirectory() / "config.json"));
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.unpackedRoot = root;
    CharacterSave save;
    save.character = 7;
    save.color = 3;
    save.progress().experience = levelExperience(60);
    PlayOptions options;
    options.welcome = false;
    options.position = world.startPoint(0)->position;
    options.items = {{"ELECICON", *options.position}, {"XRAYICON", *options.position}};
    const std::array party{PartyMember{0, save}};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 i = 0; i < 180; ++i) {
        scene.update(1.0 / 30, {});
    }
    const auto& inventory = scene.actor(0)->save().progress().inventory;
    REQUIRE(inventory.powerup(powerup::kWeapon, 2) != nullptr);
    REQUIRE(inventory.powerup(powerup::kSpecial, 2) != nullptr);
    Input input;
    PlayerControlReader controls;
    const auto step = [&](bool up) {
        input.beginPoll();
        PadSnapshot pad;
        pad.connected = true;
        pad.buttons[static_cast<usize>(PadButton::DpadUp)] = up;
        input.setPad(0, pad);
        const auto buttons = controls.read(input, config.play, false, 0, 1.0f / 30);
        PlayScene::Inputs inputs;
        inputs[0].selector = {buttons.selectorUp, buttons.selectorDown, buttons.selectorLeft,
                              buttons.selectorRight};
        scene.update(1.0 / 30, inputs);
    };
    step(true);
    for (s32 i = 0; i < 40; ++i) {
        step(false);
    }
    REQUIRE(scene.overlay().hud().selector(0).showing());
    const auto selected = static_cast<usize>(scene.overlay().hud().selector(0).selection());
    REQUIRE(inventory.powerups[selected].on);
    step(true);
    CHECK_FALSE(inventory.powerups[selected].on);
    step(false);
    step(true);
    CHECK(inventory.powerups[selected].on);
}
