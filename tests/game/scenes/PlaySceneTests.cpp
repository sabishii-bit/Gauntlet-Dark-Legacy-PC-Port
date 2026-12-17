#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/ModelSet.h"
#include "engine/assets/StringTable.h"
#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/ui/Canvas.h"
#include "engine/world/SelectionHighlight.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/app/Scenario.h"
#include "game/bosses/BossSequence.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/characters/Inventory.h"
#include "game/characters/Party.h"
#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/critters/Critters.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyAnimator.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/EnemyMissiles.h"
#include "game/enemies/Generators.h"
#include "game/hud/ChallengeHud.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelTriggers.h"
#include "game/level/LevelWorld.h"
#include "game/level/TowerAccess.h"
#include "game/players/ComboMove.h"
#include "game/players/PlayerControls.h"
#include "game/players/PowerupEffects.h"
#include "game/players/TurboMeter.h"
#include "game/scenes/GatewayTower.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/SceneSelection.h"
#include "game/tower/LevelBeaten.h"
#include "game/widgets/ScrollBox.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

constexpr f32 kPi = std::numbers::pi_v<f32>;

f32 sumnerBeamAlpha(const LevelWorld& world) {
    const auto& objects = world.layout().objects();
    for (usize i = 0; i < objects.size(); ++i) {
        if (objects[i].name == "L1XPLOWERLIGHTR") {
            return world.objectAlpha(i);
        }
    }
    FAIL("Sumner's authored beam is missing");
    return -1;
}

bool awaitingEntrance(const PlayScene& scene) {
    if (scene.spawning()) {
        return true;
    }
    for (s32 player = 0; player < PlayScene::kPlayerCount; ++player) {
        if (scene.animator(player) != nullptr && scene.animator(player)->entering()) {
            return true;
        }
    }
    return false;
}

std::filesystem::path unpackedRoot() {
    return test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
}

TEST_CASE("a closed play scene has no per-player state", "[game][screens]") {
    PlayScene scene;
    for (const s32 player : {-1, 0, 1, 2, 3, 4}) {
        REQUIRE(scene.actor(player) == nullptr);
        REQUIRE(scene.animator(player) == nullptr);
        REQUIRE(scene.turboMeter(player) == nullptr);
        REQUIRE_FALSE(scene.fallen(player));
        REQUIRE_FALSE(scene.weaponHeld(player));
        REQUIRE_FALSE(scene.seatFigureDirectory(player).has_value());
    }
    REQUIRE_FALSE(scene.memberFigureDirectory(usize{0}).has_value());
    REQUIRE(scene.party().empty());
    scene.close();
    scene.close();
    REQUIRE(scene.actorCount() == 0);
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
    // Select an authored two-player fade bridge, then locate an actual triangle
    // on its deck. No invented floor ID is inserted into the enemy's state.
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
    auto& enemies = scene.enemies();
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kStandCastWay;
    spawn.position = support->point;
    spawn.placed = true;
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    REQUIRE(enemies.alive(*enemy));
    // This bridge fades but never moves: attachment state is intentionally empty.
    // The trigger integration must query its static contact, not just floorOf().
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
        enemies.hurt(*enemy, EnemyHit{.damage = 100000, .player = 0, .where = std::nullopt});
        REQUIRE_FALSE(enemies.alive(*enemy));
        // A dying body still rests on the bridge; it must no longer retain it.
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
    // fn_8005F0F4 uses the class's full width for both pickups and pressure pads.
    // This point overlaps the native .5-half-width box and .7-radius broad phase,
    // but lies beyond the remake's .75-radius movement body's contact reach.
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
    // A debug position skips the entrance camera, not the materialisation hold.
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
                // Cards use one quarter of the fitted canvas, not the widescreen viewport.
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
    drawCount(false); // prepare any lazily loaded scene artwork
    const auto disabled = drawCount(false);
    config.camera.compass = true;
    CHECK(drawCount(false) > disabled);
    CHECK(drawCount(true) == disabled);
    config.camera.compass = false;
    CHECK(drawCount(false) == disabled);

    // Pausing freezes every presentation owner, not only the player and camera. A render
    // frame must not replay the last simulation interval at a different interpolation alpha.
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

    // A menu over a game that goes on hides the compass as the pause does, while the frames
    // still blend between the simulation's ticks.
    config.camera.compass = true;
    const auto shown = drawCount(false);
    REQUIRE(shown > disabled);
    scene.setMenuOver(true);
    CHECK(scene.menuOver());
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
    // Native E1 instance 147 is the gold chest on the descending switch platform.
    usize index = 0;
    while (index < scene.chests().size() && scene.chests().chest(index).instance != 147) {
        ++index;
    }
    REQUIRE(index < scene.chests().size());
    const auto& chest = scene.chests().chest(index);
    REQUIRE(chest.floor);
    const Vec3 initial = chest.figure.position();
    auto& enemies = scene.enemies();
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = initial - Vec3{0, ItemFigure::kFloorLift, 0};
    const auto enemy = enemies.spawn(spawn, {});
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
    // Consume the camera cue; subsequent updates take the paused gameplay path.
    scene.update(1.0 / 60, {});
    REQUIRE(scene.switchCutscene().active());
    const auto stun = enemies.stunTicksOf(*enemy);
    const auto action = enemies.animatorOf(*enemy)->action();
    usize descendingFrames = 0;
    for (s32 frame = 0; frame < 600 && scene.switchCutscene().active(); ++frame) {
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
    CHECK_FALSE(scene.switchCutscene().active());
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
    // This is an 80-second ambience test in an active enemy level. Keep the
    // listener alive through the native inventory rule, not a stalled death cue.
    for (auto& member : party) {
        member.save.progress().inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0, -1);
    }
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    usize organ = scene.ambience().size();
    for (usize i = 0; i < scene.ambience().size(); ++i) {
        const auto& emitter = scene.ambience().emitter(i);
        if (emitter.bank->entry(emitter.sound).name == "S_ORGANIST") {
            organ = i;
        }
    }
    REQUIRE(organ < scene.ambience().size());
    REQUIRE(scene.ambience().emitter(organ).parent == 667);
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
                REQUIRE(scene.ambience().emitter(organ).loudness > 0);
                CHECK(world.triggers().opened(663)); // E1LITEBEAM shares the man's trigger chain.
                CHECK(world.triggers().opened(667));
                REQUIRE(sounds.isPlaying(scene.ambience().emitter(organ).handle));
                CHECK(peak > 0.01f);
                peak = 0;
            }
        }
    };
    listenFor(80);
    CHECK_FALSE(scene.fallen(0));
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
    // The shots go back toward the entrance, into the clear: facing the field, the knight
    // would answer the zombies rising there with a throw instead.
    PlayOptions options = scenario.tower;
    options.yaw = world.startPoint(0)->rotation.y + kPi;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 shot = 0; shot < 2; ++shot) {
        for (s32 tick = 0; tick < 120; ++tick) {
            REQUIRE(scene.update(1.0 / 30, {}) == PlayOutcome::Running);
        }
        REQUIRE(scene.missiles().count() == 0);
        for (s32 tick = 0; tick < 90 && scene.missiles().count() == 0; ++tick) {
            PlayScene::Inputs input{};
            input[0].attack = true;
            input[0].attackPressed = tick == 0;
            REQUIRE(scene.update(1.0 / 30, input) == PlayOutcome::Running);
        }
        REQUIRE(scene.missiles().count() > 0);
        const auto& missile = scene.missiles().missile(0);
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
    REQUIRE(scene.selector(0).showing());
    const auto selected = static_cast<usize>(scene.selector(0).selection());
    REQUIRE(inventory.powerups[selected].on);
    step(true);
    CHECK_FALSE(inventory.powerups[selected].on);
    step(false);
    step(true);
    CHECK(inventory.powerups[selected].on);
}

TEST_CASE("sparse party ids keep their state together across harm and scene reopening",
          "[game][screens][game-over][scene-fixture-baseline][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("G1");
    REQUIRE(level.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level() != nullptr);
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave first;
    first.name = "THREE";
    first.color = 1;
    first.progress().health = 300;
    first.gold = 40;
    CharacterSave second = first;
    second.name = "ONE";
    second.progress().health = 700;
    second.gold = 90;
    const std::vector<PartyMember> party{PartyMember{3, first, 7, false, 80.0f, {9, 4}},
                                         PartyMember{1, second, 2, false, 20.0f, {6}}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{13.2f, 10.2f, -59.0f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.actorCount() == 2);
    REQUIRE(scene.actor(0) == nullptr);
    REQUIRE(scene.actor(2) == nullptr);
    REQUIRE(scene.actor(3) != nullptr);
    REQUIRE(scene.actor(1) != nullptr);
    REQUIRE(scene.actor(3)->save().name == "THREE");
    REQUIRE(scene.actor(1)->save().name == "ONE");
    REQUIRE(scene.turboMeter(3)->held() == Approx(80.0f));
    REQUIRE(scene.turboMeter(1)->held() == Approx(20.0f));
    REQUIRE(scene.memberFigureDirectory(usize{0}) == scene.seatFigureDirectory(s32{3}));
    REQUIRE(scene.memberFigureDirectory(usize{1}) == scene.seatFigureDirectory(s32{1}));

    const auto positionBeforeSave = scene.actor(3)->position();
    const auto characterBeforeSave = scene.actor(3)->save().toJson();
    scene.setSaveSlot(3, 5);
    scene.setSaveSlot(0, 6); // absent input id is not a vector index
    CHECK(scene.party()[0].slot == 5);
    CHECK(scene.party()[1].slot == 2);
    CHECK(scene.actor(3)->position() == positionBeforeSave);
    CHECK(scene.actor(3)->save().toJson() == characterBeforeSave);
    scene.setSaveSlot(3, 7);

    ClassDataSet classes;
    REQUIRE(classes.load(root / "PDATA"));
    const ClassStats* stats = classes.stats(first.character);
    REQUIRE(stats != nullptr);
    const f32 remaining =
        static_cast<f32>(first.health()) -
        (100.0f * world.level()->tuning.damage - armorDefense(*stats, first.progress()));
    scene.hurtPlayer(3, 100.0f, HurtKind::Blow);
    // Damage keeps its fractional part; only the status/save integer is rounded.
    REQUIRE(scene.actor(3)->save().health() == std::lround(remaining));
    REQUIRE(scene.runtime(3) != nullptr);
    REQUIRE(static_cast<f32>(scene.actor(3)->save().health()) + scene.runtime(3)->healthFraction ==
            Approx(remaining));
    REQUIRE(scene.actor(1)->save().health() == 700);
    REQUIRE_FALSE(scene.fallen(1));
    const auto expectedExperience =
        second.experience() + static_cast<s32>(250.0f * world.level()->tuning.experienceScale(
                                                            experienceLevel(second.experience())));
    scene.awardExperience(1, 250);
    REQUIRE(scene.actor(1)->save().experience() == expectedExperience);
    REQUIRE(scene.actor(3)->save().experience() == first.experience());
    scene.awardExperience(1, 0, true); // zero-XP kills still contribute to the end-level tally
    scene.awardExperience(1, 0, false);
    REQUIRE(scene.levelResults().size() == 2);
    REQUIRE(scene.levelResults()[1].player == 1);
    REQUIRE(scene.levelResults()[1].totals[1] == 2);
    REQUIRE(scene.levelResults()[1].totals[2] == expectedExperience - second.experience());
    scene.hurtPlayer(3, 1000.0f, HurtKind::Burn);
    REQUIRE(scene.fallen(3));
    REQUIRE_FALSE(scene.fallen(1));
    REQUIRE(scene.levelResults().size() == 1);
    REQUIRE(scene.levelResults()[0].player == 1);
    REQUIRE(scene.turboMeter(3)->held() == 0.0f);
    REQUIRE(scene.turboMeter(1)->held() > 20.0f);
    const auto carried = scene.party();
    REQUIRE(carried.size() == 2);
    REQUIRE(carried[0].player == 3);
    REQUIRE(carried[0].slot == std::optional<usize>{7});
    REQUIRE(carried[0].fallen);
    REQUIRE(carried[0].save.health() == 300); // death carries the entry save, not the wounded one
    REQUIRE(carried[0].save.gold == 40);
    REQUIRE(carried[0].helpHeard == std::vector<s32>{4, 9});
    REQUIRE(carried[1].player == 1);
    REQUIRE(carried[1].slot == std::optional<usize>{2});
    REQUIRE_FALSE(carried[1].fallen);
    REQUIRE(carried[1].save.experience() == expectedExperience);
    REQUIRE(carried[1].helpHeard == std::vector<s32>{6});

    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 300; ++i) {
        REQUIRE(scene.update(1.0 / 60.0, still) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(scene.gameOver().active());
    REQUIRE_FALSE(scene.canPause(3));
    REQUIRE(scene.canPause(1));
    REQUIRE_FALSE(scene.canJoin(0)); // only the tower takes anyone new
    scene.hurtPlayer(1, 10000.0f, HurtKind::Burn);
    REQUIRE_FALSE(scene.gameOver().active());
    REQUIRE_FALSE(scene.canPause(1));
    // Everyone fallen and the last death played out, the party goes back to the tower as
    // it came in: no defeat caption (game_main's all-dead case).
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 i = 0; i < 1200 && outcome == PlayOutcome::Running; ++i) {
        outcome = scene.update(1.0 / 60.0, still);
    }
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(scene.destination().isTower());
    REQUIRE_FALSE(scene.gameOver().active());
    REQUIRE(scene.levelResults().empty());
    // Quitting the game is what plays the defeat sequence.
    scene.startGameOver();
    REQUIRE(scene.gameOver().active());
    REQUIRE_FALSE(scene.canPause(0));
    for (s32 i = 0; i < GameOver::kDurationTicks - 1; ++i) {
        REQUIRE(scene.update(1.0 / 60.0, still) == PlayOutcome::Running);
    }
    REQUIRE(scene.update(1.0 / 60.0, still) == PlayOutcome::GameOver);
    REQUIRE(scene.party()[0].save.health() == 300);
    REQUIRE(scene.party()[1].save.health() == 700);
    REQUIRE(scene.party()[0].slot == std::optional<usize>{7});
    REQUIRE(scene.party()[1].slot == std::optional<usize>{2});

    // Reopening implicitly closes the old scene. No death, reaction, slot or turbo leaks.
    CharacterSave replacement = first;
    replacement.name = "ZERO";
    replacement.progress().health = 400;
    const std::vector<PartyMember> next{PartyMember{0, replacement, std::nullopt, false, 5.0f, {}}};
    REQUIRE(scene.open(device, context, world, next, options));
    REQUIRE(scene.actorCount() == 1);
    REQUIRE_FALSE(scene.gameOver().active());
    REQUIRE(scene.actor(3) == nullptr);
    REQUIRE(scene.actor(1) == nullptr);
    REQUIRE(scene.animator(3) == nullptr);
    REQUIRE(scene.turboMeter(3) == nullptr);
    REQUIRE(scene.actor(0)->save().name == "ZERO");
    REQUIRE(scene.actor(0)->save().health() == 400);
    REQUIRE_FALSE(scene.fallen(0));
    REQUIRE(scene.turboMeter(0)->held() == 5.0f);
    REQUIRE_FALSE(scene.party()[0].slot.has_value());
    REQUIRE(scene.party()[0].helpHeard.empty());
    scene.close();
    REQUIRE(scene.actorCount() == 0);
    REQUIRE(scene.party().empty());
}

TEST_CASE("the party enters the tower at its entrance and walks under control",
          "[game][screens][scene-fixture-baseline][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelWorld world;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const AssetLocator assets(GDL_TEST_ASSET_DIR);
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.sounds = &sounds;
    context.assets = &assets;
    context.unpackedRoot = root;

    CharacterSave save;
    save.name = "AB";
    save.character = 0; // a blue warrior
    save.color = 1;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayScene scene;
    REQUIRE_FALSE(scene.isOpen());
    REQUIRE(scene.open(device, context, world, party));
    REQUIRE(scene.isOpen());
    REQUIRE(world.built());
    REQUIRE(scene.actorCount() == 1);
    REQUIRE(scene.actor(1) == nullptr);
    // The level's music loops from its stream when the game's files are at hand.
    const bool hasStream = assets.find("STREAMS/tower.ads").has_value();
    REQUIRE((scene.music() != kNoSound) == hasStream);
    if (hasStream) {
        REQUIRE(sounds.isPlaying(scene.music()));
    }

    const PlayerActor* actor = scene.actor(0);
    REQUIRE(actor != nullptr);
    const WorldLocator* start = world.startPoint(0);
    REQUIRE(start != nullptr);
    REQUIRE(actor->position().x == Approx(start->position.x).margin(0.01f));
    REQUIRE(actor->position().z == Approx(start->position.z).margin(0.01f));
    REQUIRE(actor->position().y == Approx(start->position.y).margin(1.0f));
    // Facing the way the marker does, in from the door: the original takes the locator's yaw
    // as stored (gPlayerStartYaw), nothing added.
    REQUIRE(std::abs(std::remainder(actor->yaw() - start->rotation.y, 2.0f * kPi)) < 1e-4f);
    REQUIRE(scene.camera().marker() >= 0);
    REQUIRE(scene.sumner().loaded());
    // The stained-glass light over the door waits for the temple's shards.
    for (usize i = 0; i < world.layout().objects().size(); ++i) {
        if (world.layout().objects()[i].name == "L1XPUPPERLIGHTR") {
            REQUIRE(world.objectAlpha(i) == 0.0f);
        }
    }

    // A new party is welcomed: Sumner's scroll holds the tower still, page by page on the
    // button after each page's hold.
    PlayScene::Inputs inputs{};
    inputs[0].move = MoveInput{Vec2{0.0f, 1.0f}, 1.0f};
    // First the party materialises, held still under the level's title with its effect at its
    // feet, seen from the start camera holding at the entrance marker; the camera then rides
    // in to the follow camera and the scroll unrolls.
    const Vec3 spawn = actor->position();
    REQUIRE(scene.spawning());
    REQUIRE(scene.spawnEffectCount() == 1);
    REQUIRE(scene.intro() == PlayScene::Intro::None);
    REQUIRE(scene.startCamera().phase() == StartCamera::Phase::Hold);
    const std::optional<WorldCamera> entrance = world.entranceCamera();
    REQUIRE(entrance.has_value());
    REQUIRE(scene.viewCamera().position == entrance->position);
    REQUIRE(scene.viewCamera().position != scene.camera().camera().position);
    s32 spawnTicks = 0;
    for (; spawnTicks < 600 && scene.spawning(); ++spawnTicks) {
        REQUIRE(scene.update(1.0 / 60.0, inputs) == PlayOutcome::Running);
        REQUIRE(actor->position() == spawn);
        if (scene.startCamera().phase() == StartCamera::Phase::Hold) {
            REQUIRE(scene.viewCamera().position == entrance->position);
        }
        if (spawnTicks == 30) {
            // Held still, the body still plays its entrance.
            REQUIRE(scene.animator(0) != nullptr);
            REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::Start);
            REQUIRE(scene.animator(0)->player().frame() > 0.0f);
        }
    }
    REQUIRE_FALSE(scene.spawning());
    REQUIRE(spawnTicks >= StartCamera::kHoldTicks);
    REQUIRE(spawnTicks < StartCamera::kHoldTicks + 120);
    REQUIRE(scene.viewCamera().position == scene.camera().camera().position);
    REQUIRE(scene.intro() == PlayScene::Intro::Scroll);
    const ScrollBox& scroll = scene.scroll();
    REQUIRE(scroll.active());
    REQUIRE(scroll.pageCount() == 5);
    // The crystals wait unseen for Sumner to reveal them.
    REQUIRE(world.placedItems().revealing());
    const PlayScene::Inputs still{};
    PlayScene::Inputs accept{};
    accept[0].menu.select = true;
    // Back cannot leave the tower while the scroll is up.
    PlayScene::Inputs back{};
    back[0].menu.back = true;
    REQUIRE(scene.update(1.0 / 60.0, back) == PlayOutcome::Running);
    REQUIRE(scroll.active());
    for (usize page = 0; page < scroll.pageCount(); ++page) {
        REQUIRE(scroll.page() == page);
        REQUIRE_FALSE(scene.canPause(0)); // Start belongs to the scroll, not the pause menu.
        for (s32 i = 0; i < 16; ++i) {
            REQUIRE(scene.update(1.0 / 60.0, inputs) == PlayOutcome::Running);
        }
        PlayScene::Inputs unjoined{};
        unjoined[3].menu.buttonPressed = true;
        scene.update(1.0 / 60.0, unjoined);
        REQUIRE(scroll.page() == page);
        accept = {};
        switch (page % 5) {
        case 0: accept[0].menu.buttonPressed = true; break;
        case 1: accept[0].menu.start = true; break;
        case 2: accept[0].menu.back = true; break;
        case 3: accept[0].menu.select = true; break;
        default: accept[0].menu.pointerPressed = true; break;
        }
        scene.update(1.0 / 60.0, accept);
    }
    REQUIRE(actor->position() == spawn);
    // The scroll burns away, then the camera cuts to the crystals as Sumner gestures, and the
    // party stays put for the cut's three hundred ticks.
    REQUIRE(scroll.burning());
    for (s32 i = 0; i < 60 && scene.intro() == PlayScene::Intro::Scroll; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.intro() == PlayScene::Intro::Crystal);
    scene.update(1.0 / 60.0, still); // the gesture cuts in on the next tick
    REQUIRE(scene.sumner().gesturing());
    REQUIRE(scene.viewCamera().position != scene.camera().camera().position);
    s32 heldTicks = 0;
    while (scene.intro() == PlayScene::Intro::Crystal && heldTicks < 400) {
        scene.update(1.0 / 60.0, inputs);
        ++heldTicks;
        REQUIRE(actor->position() == spawn);
    }
    REQUIRE(heldTicks >= PlayScene::kCrystalTicks - 1);
    REQUIRE(heldTicks <= PlayScene::kCrystalTicks);
    REQUIRE(scene.intro() == PlayScene::Intro::Done);
    // Over the cut every crystal has glowed in, the nearest first; Sumner's beam stays dark
    // with the party far from him.
    REQUIRE_FALSE(world.placedItems().revealing());
    REQUIRE(sumnerBeamAlpha(world) == 0.0f);
    REQUIRE(scene.viewCamera().position == scene.camera().camera().position);

    // Half a second of walking forward moves the character and the camera follows.
    const Vec3 before = actor->position();
    const Vec3 cameraBefore = scene.camera().camera().position;
    for (s32 i = 0; i < 30; ++i) {
        REQUIRE(scene.update(1.0 / 60.0, inputs) == PlayOutcome::Running);
    }
    REQUIRE(glm::distance(actor->position(), before) > 1.0f);
    REQUIRE(glm::distance(scene.camera().camera().position, cameraBefore) > 0.1f);

    // The body played the class's entrance during the cut; a full stick runs.
    const PlayerAnimator* animator = scene.animator(0);
    REQUIRE(animator != nullptr);
    REQUIRE(animator->pose().size() == 26);
    usize mostVoices = sounds.voiceCount();
    for (s32 i = 0; i < 150; ++i) {
        scene.update(1.0 / 60.0, inputs);
        sounds.update();
        mostVoices = std::max(mostVoices, sounds.voiceCount());
    }
    REQUIRE((animator->action() == PlayerAnimator::Action::Run1 ||
             animator->action() == PlayerAnimator::Action::Run2));
    // Each half cycle of running sets a foot down on the stone.
    if (AssetLocator(root).find("audio/COMMON.vbk")) {
        REQUIRE(mostVoices > (hasStream ? 1U : 0U));
    }
    REQUIRE(scene.animator(1) == nullptr);

    scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
    REQUIRE(device.draws.size() > 10); // the level, the figures and the status boxes

    // Back does nothing in play: the tower is left through its own menus, never by a slip.
    PlayScene::Inputs leave{};
    leave[0].menu.back = true;
    REQUIRE(scene.update(1.0 / 60.0, leave) == PlayOutcome::Running);
    REQUIRE(scene.isOpen());
    const SoundHandle music = scene.music();
    scene.close();
    REQUIRE_FALSE(scene.isOpen());
    REQUIRE(scene.actorCount() == 0);
    REQUIRE(scene.music() == kNoSound);
    if (hasStream) {
        sounds.update();
        REQUIRE_FALSE(sounds.isPlaying(music));
    }

    // Reopening rebuilds the tower's visit state. Release its previous borrowers first.
    // A party with experience walks in without the welcome.
    CharacterSave veteran = save;
    veteran.progress().experience = 500;
    PlayScene again;
    REQUIRE(again.open(device, context, world, std::vector<PartyMember>{PartyMember{0, veteran}}));
    REQUIRE(again.intro() == PlayScene::Intro::None);
    again.close();
}

TEST_CASE("a scenario's options place the party and skip the welcome",
          "[game][screens][tower-lights][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelWorld world;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const AssetLocator assets(GDL_TEST_ASSET_DIR);
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.sounds = &sounds;
    context.assets = &assets;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.position = Vec3{19.3f, -2.0f, -62.0f}; // on one of the crystals
    options.yaw = 1.0f;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.intro() == PlayScene::Intro::None);
    // Placed by the options, the party is seen from the follow camera from the first frame.
    REQUIRE(scene.spawning());
    REQUIRE_FALSE(scene.canJoin(1)); // nobody joins while the party arrives
    REQUIRE_FALSE(scene.startCamera().active());
    REQUIRE(scene.viewCamera().position == scene.camera().camera().position);
    const PlayerActor* actor = scene.actor(0);
    REQUIRE(actor != nullptr);
    REQUIRE(actor->position().x == Approx(19.3f));
    REQUIRE(actor->position().z == Approx(-62.0f));
    REQUIRE(actor->yaw() == Approx(1.0f));
    // A first-level character wears the first costume tier and holds the first weapon.
    REQUIRE(scene.seatFigureDirectory(0).has_value());
    REQUIRE(scene.seatFigureDirectory(0)->filename() == "YEL00");
    REQUIRE(scene.weaponHeld(0));
    // Far from Sumner his beam stays dark.
    REQUIRE(sumnerBeamAlpha(world) == 0.0f);
    // Standing among the crystals, the party picks one up on the first step: it counts for
    // the first realm's gate.
    REQUIRE(actor->save().progress().crystals[1] == 0);
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < PlayScene::kSpawnTicks + 4; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(actor->save().progress().crystals[1] >= 1);
    // Arrived in the tower, a player not in the party may join; one in it may not.
    REQUIRE_FALSE(scene.spawning());
    REQUIRE(scene.canJoin(1));
    REQUIRE_FALSE(scene.canJoin(0));
    REQUIRE(world.placedItems().visibleCount() < 15);
    REQUIRE_FALSE(world.placedItems().revealing()); // no welcome, nothing was hidden
    // The card rises over the taker's box and the count shows what the gate wants.
    REQUIRE(scene.pickups().cards().size() == 1);
    REQUIRE(scene.pickups().cards()[0].player == 0);
    REQUIRE(scene.pickups().cards()[0].texture == PickupHud::kCrystalCard);
    REQUIRE(scene.pickups().counts(0)[0].showing());
    REQUIRE(scene.pickups().counts(0)[0].count == actor->save().progress().crystals[1]);
    REQUIRE(scene.pickups().counts(0)[0].total == 15);
    // And a fresh party can be made to skip the welcome, or an old one to get it.
    scene.close();
    options.welcome = true;
    save.progress().experience = 500;
    const std::vector<PartyMember> veterans{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, veterans, options));
    REQUIRE(scene.spawning());
    for (s32 i = 0; i < PlayScene::kSpawnTicks; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.intro() == PlayScene::Intro::Scroll);
    scene.close();
    // The realms' ambience: standing by the Battlefield portal, its drums start to loop.
    options.welcome = false;
    options.position = Vec3{82.0f, 10.0f, 161.0f};
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.ambience().size() == 53);
    REQUIRE(scene.ambience().playingCount() == 0);
    scene.update(1.0 / 60.0, still);
    REQUIRE(scene.ambience().playingCount() >= 1);
    scene.pauseGameplaySounds();
    CHECK(scene.ambience().playingCount() == 0);
    scene.update(1.0 / 60.0, still);
    CHECK(scene.ambience().playingCount() >= 1);
    scene.close();
    REQUIRE(scene.ambience().size() == 0);
    // Standing at Sumner's lectern activates the authored beam pad after arrival.
    REQUIRE(scene.open(device, context, world, party, options));
    const Vec3 lectern = scene.sumner().position();
    scene.close();
    options.position = lectern + Vec3{2.0f, 0.0f, 2.0f};
    REQUIRE(scene.open(device, context, world, party, options));
    const auto& objects = world.layout().objects();
    const auto window = std::ranges::find(objects, "L1XPLIGHTRAY01", &WorldObject::name);
    REQUIRE(window != objects.end());
    const auto windowIndex = static_cast<usize>(window - objects.begin());
    REQUIRE(world.objectAlpha(windowIndex) == 0.0f);
    REQUIRE(sumnerBeamAlpha(world) == 0.0f);
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(sumnerBeamAlpha(world) > 0.0f);
    REQUIRE(world.objectAlpha(windowIndex) == 0.0f); // Sumner cannot reveal the Temple's beam
    REQUIRE(world.placedItems().size() > 0);
    scene.close();
}

TEST_CASE("back from the Underworld's throne the tower opens GarmMessage before its ceremonies",
          "[game][screens][welcome][promotion][tower-relics][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    const bool promotion = GENERATE(true, false);
    CAPTURE(step, promotion);
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    const auto throne = levels.byName("F2");
    REQUIRE(throne.has_value());
    CharacterSave save;
    save.name = "AB";
    save.progress().experience = levelExperience(30);
    if (promotion) {
        save.progress().promotedLevel = 29; // the thirtieth level's promotion waits for the tower
    } else {
        save.progress().relics.addRune(0); // the first runestone waits to be set in its place
    }
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    options.arriving = true;
    options.arrivalWorld = static_cast<u32>(throne->realmId);
    options.beaten = LevelBeaten{throne->realmId, throne->index};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    CHECK(scene.levelBeaten() == options.beaten);
    const auto ceremony = [&] {
        return promotion ? scene.promotion().active() : scene.towerRelics().active();
    };
    REQUIRE(ceremony());
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 1200 && scene.spawning(); ++i) {
        REQUIRE_FALSE(scene.scroll().active());
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.spawning());
    // The tick the party stands, Sumner's scroll unrolls: the two pages of GARMMESSAGE.
    REQUIRE(scene.scroll().active());
    CHECK(scene.scroll().pageCount() == 2);
    REQUIRE_FALSE(scene.scroll().lines().empty());
    CHECK(scene.scroll().lines().front() == "The spirit of Garm has absorbed the");
    CHECK(scene.intro() == PlayScene::Intro::None);
    // It holds everything: the ceremony waits unseen behind it, the party is seen from its own
    // camera over its boxes, and nobody walks, pauses or joins.
    PlayScene::Inputs walk{};
    walk[0].move = MoveInput{Vec2{0.0f, 1.0f}, 1.0f};
    const Vec3 position = scene.actor(0)->position();
    const auto heldBehind = [&] {
        REQUIRE(scene.actor(0)->position() == position);
        REQUIRE(ceremony());
        REQUIRE_FALSE(scene.cinematicBars());
        REQUIRE(scene.hudVisible());
        REQUIRE_FALSE(scene.showingRelicCeremony());
        REQUIRE(scene.viewCamera().position == scene.camera().camera().position);
        REQUIRE_FALSE(scene.canPause(0));
        REQUIRE_FALSE(scene.canJoin(1));
    };
    heldBehind();
    for (usize page = 0; page < 2; ++page) {
        for (s32 i = 0; i < 20; ++i) {
            scene.update(step, walk);
            heldBehind();
        }
        PlayScene::Inputs accept{};
        accept[0].menu.select = true;
        scene.update(step, accept);
    }
    // It burns away, and only then does the ceremony take the tower.
    for (s32 i = 0; i < 300 && scene.scroll().active(); ++i) {
        heldBehind();
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.scroll().active());
    scene.update(step, still);
    CHECK(scene.cinematicBars());
    CHECK(scene.showingRelicCeremony() == !promotion);
    for (s32 i = 0; i < 4000 && ceremony(); ++i) {
        scene.update(step, still);
    }
    REQUIRE_FALSE(ceremony());
    CHECK_FALSE(scene.scroll().active()); // shown once an arrival
    scene.close();
    CHECK_FALSE(scene.levelBeaten().has_value());
}

using test::backFromGarm;
using test::garmBeaten;
using test::GatewayTower;

TEST_CASE("back from beating Garm, Sumner tells the party once that his gateways have woken",
          "[game][screens][welcome][gateways][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    GatewayTower tower;
    PlayScene& scene = tower.scene;
    tower.arrive(std::vector{PartyMember{0, garmBeaten("AB")}}, step);
    // The worlds past the gateways were looked for once, as the tower opened.
    CHECK(tower.gateways.asks == 1);
    // The tick the party stands, his first page unrolls, and the character has been told: as
    // it is and as it came in, which a level given up goes back to.
    REQUIRE(tower.tellingGateways());
    REQUIRE(scene.scroll().page() == 0);
    const usize pages = scene.scroll().pageCount();
    CHECK(pages == 3);
    CHECK(scene.party()[0].save.gatewaysAnnounced);
    CHECK(scene.runtime(0)->entrySave.gatewaysAnnounced);
    // It holds everything as the original's message boxes do: each page takes no button for
    // its first fifteen ticks, and meanwhile nobody walks, pauses or joins.
    PlayScene::Inputs accept{};
    accept[0].menu.select = true;
    PlayScene::Inputs walk{};
    walk[0].move = MoveInput{Vec2{0.0f, 1.0f}, 1.0f};
    const Vec3 position = scene.actor(0)->position();
    for (usize page = 0; page < pages; ++page) {
        CAPTURE(page);
        scene.update(step, accept);
        REQUIRE(tower.tellingGateways());
        REQUIRE(scene.scroll().page() == page);
        for (s32 i = 0; i < 20; ++i) {
            scene.update(step, walk);
            REQUIRE(tower.tellingGateways());
            REQUIRE(scene.actor(0)->position() == position);
            REQUIRE_FALSE(scene.canPause(0));
            REQUIRE_FALSE(scene.canJoin(1));
        }
        scene.update(step, accept);
    }
    // It burns away, and only then is the party free again.
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 300 && scene.scroll().active(); ++i) {
        REQUIRE(scene.actor(0)->position() == position);
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.scroll().active());
    CHECK(scene.canPause(0));
    CHECK(scene.canJoin(1));
    // Told, the party's next arrival opens no scroll and looks for nothing on disk.
    const std::vector<PartyMember> told = scene.party();
    tower.arrive(told, step);
    CHECK_FALSE(scene.scroll().active());
    CHECK(tower.gateways.asks == 1);
    scene.close();
}

TEST_CASE("Sumner's gateways go untold until a world past them is usable, then are told once",
          "[game][screens][welcome][gateways][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    GatewayTower tower;
    std::vector<PartyMember> party{PartyMember{0, garmBeaten("AB")}};
    // Neither campaign usable: no scroll, and the character has still not been told.
    tower.gateways.offered[0].usable = false;
    tower.arrive(party, step);
    CHECK_FALSE(tower.scene.scroll().active());
    party = tower.scene.party();
    CHECK_FALSE(party[0].save.gatewaysAnnounced);
    // One installed later: the next arrival tells it.
    tower.gateways.offered[1].usable = true;
    tower.arrive(party, step);
    REQUIRE(tower.tellingGateways());
    tower.readThrough(step);
    party = tower.scene.party();
    CHECK(party[0].save.gatewaysAnnounced);
    // The other installed after that brings no second scroll.
    tower.gateways.offered[0].usable = true;
    tower.arrive(party, step);
    CHECK_FALSE(tower.scene.scroll().active());
    tower.scene.close();
}

TEST_CASE("only those that beat Garm hear of the gateways, never online or on the way back",
          "[game][screens][welcome][gateways][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    GatewayTower tower;
    CharacterSave unbeaten;
    unbeaten.name = "CD";
    unbeaten.progress().experience = levelExperience(40);
    // A party none of whom has beaten Garm is told nothing, and nothing is looked for.
    tower.arrive(std::vector{PartyMember{0, unbeaten}}, step);
    CHECK_FALSE(tower.scene.scroll().active());
    CHECK(tower.gateways.asks == 0);
    // Online the scene has no gateways: nothing is told, and the party stays owed.
    const std::vector<PartyMember> mixed{PartyMember{0, garmBeaten("AB")},
                                         PartyMember{1, unbeaten}};
    tower.arrive(mixed, step, backFromGarm(), false);
    CHECK_FALSE(tower.scene.scroll().active());
    CHECK_FALSE(tower.scene.party()[0].save.gatewaysAnnounced);
    CHECK(tower.gateways.asks == 0);
    // Taken back from the select screen (or from the tower's own shop), the tower opens no
    // arrival scroll.
    const PlayOptions back = tower.scene.reentry();
    CHECK_FALSE(back.gatewayScroll);
    tower.arrive(mixed, step, back);
    CHECK_FALSE(tower.scene.scroll().active());
    CHECK(tower.gateways.asks == 0);
    // Arriving afresh, the one who beat Garm is told and the other is not.
    tower.arrive(mixed, step);
    REQUIRE(tower.tellingGateways());
    const std::vector<PartyMember> told = tower.scene.party();
    CHECK(told[0].save.gatewaysAnnounced);
    CHECK_FALSE(told[1].save.gatewaysAnnounced);
    tower.scene.close();
}

TEST_CASE("back from the Underworld's throne, Sumner tells of his gateways after GarmMessage",
          "[game][screens][welcome][gateways][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    GatewayTower tower;
    PlayScene& scene = tower.scene;
    PlayOptions options = backFromGarm();
    options.arrivalWorld = static_cast<u32>(TowerAccess::kUnderworldWorld);
    options.beaten = LevelBeaten{TowerAccess::kUnderworldWorld, 1};
    tower.arrive(std::vector{PartyMember{0, garmBeaten("AB")}}, step, options);
    // GarmMessage first; the character is told only once Sumner's own page is up.
    REQUIRE(scene.scroll().active());
    REQUIRE(scene.scrollLook());
    CHECK(scene.scroll().pageCount() == 2);
    CHECK_FALSE(scene.party()[0].save.gatewaysAnnounced);
    // Read through, it gives way straight to his word of the gateways, with no tick between
    // in which anyone might move, pause or join.
    PlayScene::Inputs accept{};
    accept[0].menu.select = true;
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 2000 && !tower.tellingGateways(); ++i) {
        REQUIRE(scene.scroll().active());
        REQUIRE_FALSE(scene.canPause(0));
        REQUIRE_FALSE(scene.canJoin(1));
        scene.update(step, i % 2 == 0 ? accept : still);
    }
    REQUIRE(tower.tellingGateways());
    CHECK(scene.party()[0].save.gatewaysAnnounced);
    tower.readThrough(step);
    scene.update(step, still);
    CHECK_FALSE(scene.scroll().active());
    scene.close();
}

TEST_CASE("a new party's welcome turns a joining player away only while it runs",
          "[game][screens][welcome][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, std::vector<PartyMember>{PartyMember{0, save}}));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 1200 && scene.spawning(); ++i) {
        REQUIRE_FALSE(scene.canJoin(1));
        scene.update(step, still);
    }
    // Sumner's scroll holds everything, and then his cut to the crystals holds the party.
    REQUIRE(scene.intro() == PlayScene::Intro::Scroll);
    PlayScene::Inputs accept{};
    accept[0].menu.select = true;
    for (s32 i = 0; i < 2000 && scene.intro() == PlayScene::Intro::Scroll; ++i) {
        REQUIRE_FALSE(scene.canJoin(1));
        scene.update(step, i % 20 == 19 ? accept : still);
    }
    REQUIRE(scene.intro() == PlayScene::Intro::Crystal);
    for (s32 i = 0; i < 1200 && scene.intro() == PlayScene::Intro::Crystal; ++i) {
        REQUIRE_FALSE(scene.canJoin(1));
        scene.update(step, still);
    }
    REQUIRE(scene.intro() == PlayScene::Intro::Done);
    // Welcomed, the party is in the tower like any other: a Start on another controller joins.
    CHECK(scene.canJoin(1));
    CHECK_FALSE(scene.canJoin(0));
    scene.close();
}

TEST_CASE("the tower tells a short party what a gate wants and congratulates a ready one",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelWorld world;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    const AssetLocator assets(GDL_TEST_ASSET_DIR);
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.sounds = &sounds;
    context.assets = &assets;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    PlayOptions options;
    options.welcome = false;
    const PlayScene::Inputs still{};
    // In the first realm's force field with no crystals: the scroll says what it wants.
    options.position = Vec3{22.0f, -1.9f, -76.0f};
    PlayScene scene;
    {
        const std::vector<PartyMember> party{PartyMember{0, save}};
        REQUIRE(scene.open(device, context, world, party, options));
        for (s32 i = 0; i < PlayScene::kSpawnTicks + 2 && !scene.scroll().active(); ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE(scene.scroll().active());
        std::string words;
        for (const std::string& line : scene.scroll().lines()) {
            words += line + " ";
        }
        REQUIRE(words.find("15 Orange Crystals") != std::string::npos);
        scene.close();
    }
    // With fourteen, taking the fifteenth opens the gate: congratulations, and remembered.
    save.progress().crystals[1] = 14;
    options.position = Vec3{19.3f, -2.0f, -62.0f};
    {
        const std::vector<PartyMember> party{PartyMember{0, save}};
        REQUIRE(scene.open(device, context, world, party, options));
        const PlayerActor* actor = scene.actor(0);
        REQUIRE(actor != nullptr);
        for (s32 i = 0; i < PlayScene::kSpawnTicks + 240 && !scene.scroll().active(); ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE(actor->save().progress().crystals[1] == -1);
        REQUIRE(scene.scroll().active());
        std::string words;
        for (const std::string& line : scene.scroll().lines()) {
            words += line + " ";
        }
        REQUIRE(words.find("Congratulations") != std::string::npos);
        REQUIRE((actor->save().progress().unlocked & 2U) != 0);
        // Sumner speaks over the scroll; leaving it burns it and cuts him off.
        const SoundHandle voice = scene.voice();
        REQUIRE(voice != kNoSound);
        REQUIRE(sounds.isPlaying(voice));
        PlayScene::Inputs accept{};
        accept[0].menu.select = true;
        for (s32 i = 0; i < 400 && scene.scroll().active() && !scene.scroll().burning(); ++i) {
            scene.update(1.0 / 60.0, i % 20 == 19 ? accept : still);
        }
        REQUIRE(scene.scroll().burning());
        REQUIRE(scene.voice() == kNoSound);
        REQUIRE_FALSE(sounds.isPlaying(voice));
        // With the scroll gone, walking on into the gate: the field hums as it thins before
        // the party and falls silent once it has gone. The stick is camera-relative, so the
        // walk first learns which way forward and right take the character.
        for (s32 i = 0; i < 200 && scene.scroll().active(); ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE_FALSE(scene.scroll().active());
        REQUIRE(scene.fieldSound() == kNoSound);
        const Vec3 gate{22.0f, -2.0f, -79.0f};
        auto step = [&](const Vec2& stick, s32 ticks) {
            PlayScene::Inputs walk{};
            walk[0].move = MoveInput{stick, 1.0f};
            const Vec3 from = actor->position();
            for (s32 i = 0; i < ticks; ++i) {
                scene.update(1.0 / 60.0, walk);
            }
            return actor->position() - from;
        };
        // The entrance, held under the scroll, plays out before the character is free.
        for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE_FALSE(awaitingEntrance(scene));
        const Vec3 forward = glm::normalize(step(Vec2{0.0f, 1.0f}, 6));
        const Vec3 right = glm::normalize(step(Vec2{1.0f, 0.0f}, 6));
        for (s32 i = 0; i < 900 && scene.fieldSound() == kNoSound; ++i) {
            const Vec3 to = gate - actor->position();
            step(glm::normalize(Vec2{glm::dot(to, right), glm::dot(to, forward)}), 1);
        }
        const SoundHandle hum = scene.fieldSound();
        REQUIRE(hum != kNoSound);
        REQUIRE(sounds.isPlaying(hum));
        for (s32 i = 0; i < 120 && scene.fieldSound() != kNoSound; ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE(scene.fieldSound() == kNoSound);
        REQUIRE_FALSE(sounds.isPlaying(hum));
        scene.close();
    }
    // At the lion statue's feet without the golden claws: told what the gate wants, while
    // the statue, whose chain of triggers starts on a spot right there, stays still.
    options.position = Vec3{3.4f, -11.7f, 10.3f};
    {
        const std::vector<PartyMember> party{PartyMember{0, save}};
        REQUIRE(scene.open(device, context, world, party, options));
        for (s32 i = 0; i < PlayScene::kSpawnTicks + 2 && !scene.scroll().active(); ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE(scene.scroll().active());
        std::string words;
        for (const std::string& line : scene.scroll().lines()) {
            words += line + " ";
        }
        REQUIRE(words.find("28 Golden Lion Claws") != std::string::npos);
        s32 statue = -1;
        const std::vector<WorldObject>& objects = world.layout().objects();
        for (usize i = 0; i < objects.size(); ++i) {
            if (objects[i].name == "L1GROUP276") {
                statue = static_cast<s32>(i);
            }
        }
        REQUIRE(statue >= 0);
        const auto track = world.worldAnimator().trackOf(statue);
        REQUIRE(track.has_value());
        REQUIRE(world.worldAnimator().held(*track));
        REQUIRE(world.worldAnimator().frame(*track) == 0.0f);
        scene.close();
    }
}

TEST_CASE("a character takes what lies in its way by the original's rules",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().inventory.keys = 8;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{19.3f, -2.0f, -50.0f};
    // A key ring, a ham, a green potion and some gold, all underfoot.
    for (const char* name : {"KEYRING", "HAM", "POT_GRE", "TREAS_GOLD"}) {
        options.items.push_back(DroppedItem{name, *options.position});
    }
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const usize placed = world.placedItems().size();
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < PlayScene::kSpawnTicks + 4; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const CharacterSave& now = scene.actor(0)->save();
    // One key fitted: the ring lies there still with two. At full health the ham stays too.
    REQUIRE(now.progress().inventory.keys == 9);
    REQUIRE(now.progress().inventory.nextPotion() == 4);
    REQUIRE(now.gold == 200);
    REQUIRE(now.health() == 500);
    usize lying = 0;
    for (usize i = placed - 4; i < placed; ++i) {
        const PlacedItems::Item& item = world.placedItems().item(i);
        lying += item.visible ? 1U : 0U;
        if (item.name == "KEYRING") {
            REQUIRE(item.visible);
            REQUIRE(item.value == 2);
        }
    }
    REQUIRE(lying == 2);
    REQUIRE(scene.pickups().cards().size() == 3); // the key, the potion, the gold
    scene.close();
}

TEST_CASE("in the fields runestones and gargoyle pieces belong to everyone, and a "
          "scroll is read where it lies",
          "[game][screens][scene-fixture-baseline][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::assetOrSkip("TEXT/scroll_e.rom");
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave first;
    first.name = "AB";
    CharacterSave second;
    second.name = "CD";
    second.character = 1;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{10.7f, 10.2f, -60.5f}; // open ground
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, first}, PartyMember{1, second}};
    REQUIRE(scene.open(device, context, world, party, options));
    // Dropped where the first stands, for it to take.
    REQUIRE(world.placeItem(device, "RUNEC2", scene.actor(0)->position()));
    REQUIRE(world.placeItem(device, "GARGEAGL", scene.actor(0)->position()));
    const PlayScene::Inputs still{};
    const Relics& mine = scene.actor(0)->save().progress().relics;
    const Relics& theirs = scene.actor(1)->save().progress().relics;
    for (s32 i = 0; i < 400 && mine.runeCount() + theirs.runeCount() == 0; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // The fields' rune (the eighth, from one) and eagle's piece each advance both
    // standing players' collections, without crediting the taker twice.
    REQUIRE(mine.hasRune(7));
    REQUIRE(theirs.hasRune(7));
    REQUIRE(mine.gargoylePieces[1] == 1);
    REQUIRE(theirs.gargoylePieces[1] == 1);
    REQUIRE_FALSE(scene.scroll().active());
    // Its scroll's third page, dropped underfoot, opens over the party and is gone.
    s32 record = -1;
    const std::vector<ItemInfo>& infos = world.layout().itemInfos();
    for (usize i = 0; i < infos.size(); ++i) {
        if (infos[i].name == "SCROLL") {
            record = static_cast<s32>(i);
        }
    }
    REQUIRE(record >= 0);
    const Relics before = mine;
    REQUIRE(world.placeItemRecord(device, record, scene.actor(0)->position(), 3));
    const usize placed = world.placedItems().size();
    for (s32 i = 0; i < 60 && !scene.scroll().active(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.scroll().active());
    REQUIRE(scene.scroll().pageCount() == 1);
    REQUIRE_FALSE(scene.scroll().lines().empty());
    REQUIRE(scene.scroll().lines().front().starts_with("Death awaits"));
    REQUIRE(world.placedItems().item(placed - 1).taken);
    REQUIRE(mine == before); // nothing kept of it
    scene.close();
}

TEST_CASE("tower play does not consume the first level's gameplay lessons",
          "[game][screens][travel][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    const bool inTower = GENERATE(true, false);
    if (!inTower) {
        REQUIRE(world.load(device, root, *levels.byName("G1")));
    }
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    PlayScene::Inputs use{};
    use[0].usePotion = true;
    scene.update(1.0 / 60.0, use);
    const auto& seen = scene.actor(0)->save().helpSeen;
    CHECK((std::ranges::find(seen, HelpMessages::kNoPotion) != seen.end()) == !inTower);
    CHECK(scene.help().showing() == !inTower);
    scene.close();
}

TEST_CASE("the whole party on one of the tower's portals travels to the level it names",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.gold = 321;
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    {
        // The first of the portals to the Forsaken Province: its tag is g1.
        const std::vector<PartyMember> party{PartyMember{0, save}};
        options.position = Vec3{45.1f, -6.5f, -112.7f};
        REQUIRE(scene.open(device, context, world, party, options));
        REQUIRE(scene.portals().size() == 49);
        const PlayScene::Inputs still{};
        PlayOutcome outcome = PlayOutcome::Running;
        s32 leavingFrames = 0;
        f32 departureCameraY = 0;
        for (s32 i = 0; i < 900 && outcome == PlayOutcome::Running; ++i) {
            outcome = scene.update(1.0 / 60.0, still);
            leavingFrames += scene.leaving() ? 1 : 0;
            if (scene.leaving()) {
                bool raised = false;
                for (usize portal = 0; portal < scene.portals().size(); ++portal) {
                    const auto& exit = scene.portals().portal(portal);
                    raised |= exit.tag == "g1" && exit.action == ExitPortals::kWaiting;
                }
                CHECK(raised);
            }
            if (leavingFrames == 1) {
                departureCameraY = scene.camera().attention().y;
            }
            if (leavingFrames == 51) {
                CHECK(scene.camera().attention().y < departureCameraY - 3.0f);
            }
        }
        REQUIRE(outcome == PlayOutcome::Travel);
        // The two-second covering transition starts with the fifty ticks of sinking and
        // spinning, not after them (do_exit 0x80077D38, world_update 0x8005674C).
        REQUIRE(leavingFrames >= 118);
        REQUIRE(leavingFrames <= 125);
        REQUIRE(scene.transition().covering());
        REQUIRE(scene.destination().name == "G1");
        REQUIRE(scene.destination().realmId == 7);
        REQUIRE(scene.party().size() == 1);
        REQUIRE(scene.party()[0].save.gold == 321); // what is carried goes along
    }
    // The fields load in the tower's place, without Sumner. Completing the stage
    // returns to the tower even when its authored next stage is unpacked.
    const std::vector<PartyMember> party = scene.party();
    const LevelRef fields = scene.destination();
    scene.close();
    REQUIRE(world.load(device, root, fields));
    REQUIRE_FALSE(world.isTower());
    REQUIRE(world.ref().title == "Fields");
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.placedItems().size() > 100);
    PlayOptions arrive;
    arrive.welcome = true; // asked for, but only the tower welcomes anyone
    arrive.arrivalWorld = LevelRef::kTowerRealm;
    arrive.arriving = true;
    REQUIRE(scene.open(device, context, world, party, arrive));
    // The level cuts in: no picture is put up over an arriving party (the original wipes
    // the map or the transition picture the moment the level has loaded).
    REQUIRE_FALSE(scene.transition().showing());
    for (s32 i = 0; i < 60; ++i) {
        scene.update(1.0 / 60.0, PlayScene::Inputs{});
    }
    REQUIRE_FALSE(scene.transition().showing());
    REQUIRE_FALSE(scene.sumner().loaded());
    REQUIRE(scene.portals().size() == 1);
    REQUIRE(scene.portals().portal(0).tag == "g2");
    REQUIRE(scene.actor(0) != nullptr);
    const Vec3 entrance = scene.actor(0)->position();
    REQUIRE(glm::distance(entrance, Vec3{24.4f, 0.0f, 2.5f}) < 3.0f); // the level's start
    scene.close();
    PlayOptions atExit;
    atExit.welcome = false;
    atExit.position = Vec3{118.3f, 86.3f, -472.5f};
    REQUIRE(scene.open(device, context, world, party, atExit));
    const PlayScene::Inputs still{};
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 i = 0; i < 900 && outcome == PlayOutcome::Running; ++i) {
        outcome = scene.update(1.0 / 60.0, still);
    }
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(scene.destination().isTower());
    scene.close();
    REQUIRE(world.load(device, root)); // and the tower loads again after it
    REQUIRE(world.isTower());
}

TEST_CASE("G1 departure dismisses a gameplay lesson without waiting for its display timer",
          "[game][screens][exit-help][portal-travel][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{118.3f, 86.3f, -472.5f};
    PlayScene scene;
    const std::array party{PartyMember{0, CharacterSave{}}};
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 frame = 0; frame < 400 && awaitingEntrance(scene); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE_FALSE(scene.leaving());
    // A normal gameplay request posts a lesson immediately before the portal
    // accepts the party. This exercises the same caption lifecycle as message22.
    PlayScene::Inputs use;
    use[0].usePotion = true;
    REQUIRE(scene.update(1.0 / 60.0, use) == PlayOutcome::Running);
    REQUIRE(scene.help().showing());
    REQUIRE(scene.help().id() == HelpMessages::kNoPotion);
    for (s32 frame = 0; frame < 120 && !scene.leaving(); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE(scene.leaving());
    // Native msgUpdate clears the timer once no player remains in states1/2/3/5;
    // DoExit uses state4. The completed caption must not freeze during descent.
    REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    CHECK_FALSE(scene.help().showing());
    CHECK(std::ranges::find(scene.actor(0)->save().helpSeen, HelpMessages::kNoPotion) !=
          scene.actor(0)->save().helpSeen.end());
}

TEST_CASE("portal departure finishes a teammate's death and accepts that player's tower choice",
          "[game][screens][assets][portal-travel][multiplayer]") {
    // do_players keeps case 8's death running and loaded false until it ends,
    // then case 0xB handles that player's Wait/Quit even while survivors exit.
    const bool quit = GENERATE(false, true);
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::FakeRenderDevice device;
    const GameConfig config;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "HERE";
    save.progress().health = 500;
    const std::vector<PartyMember> party{PartyMember{1, save, 0}, PartyMember{3, save, 1}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{118.3f, 86.3f, -472.5f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.animator(3) != nullptr);
    bool ready = false;
    for (s32 frame = 0; frame < 900 && !ready; ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
        const auto& portal = scene.portals().portal(0);
        ready = portal.action == ExitPortals::kWaiting && portal.ticksLeft <= 1;
    }
    REQUIRE(ready);
    scene.hurtPlayer(3, 5000.0f, HurtKind::Burn);
    REQUIRE_FALSE(scene.status(3).inTower);
    for (s32 frame = 0; frame < 10 && !scene.leaving(); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE(scene.leaving());
    REQUIRE_FALSE(scene.animator(3)->dead());
    const Vec3 survivor = scene.actor(1)->position();
    PlayScene::Inputs inputs{};
    inputs[1].menu.back = true; // the survivor cannot answer for the fallen lane
    inputs[1].attack = true;
    // Repeated own-button presses through the death must take effect once it ends.
    inputs[3].menu.back = quit;
    inputs[3].menu.select = !quit;
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 frame = 0; frame < 900 && outcome == PlayOutcome::Running; ++frame) {
        outcome = scene.update(1.0 / 60.0, inputs);
        CHECK(scene.actor(1)->position() == survivor);
        if (!scene.animator(3)->dead()) {
            CHECK(outcome == PlayOutcome::Running);
        }
    }
    REQUIRE(outcome == PlayOutcome::Travel);
    CHECK(scene.animator(3)->dead());
    CHECK_FALSE(scene.status(3).towerPrompt);
    CHECK(scene.status(3).active == !quit);
    CHECK(scene.party().size() == (quit ? 1 : 2));
    CHECK(scene.party()[0].player == 1);
    CHECK(scene.party()[0].slot == 0);
}

TEST_CASE("Temple and Underworld exits descend directly to their boss arenas",
          "[game][screens][assets][portal-travel][linked-results]") {
    const std::string stage = GENERATE(std::string{"E1"}, std::string{"F1"});
    const std::string arena = stage == "E1" ? "E2" : "F2";
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVEL" + stage + "/WORLDS.PS2");
    test::assetOrSkip("LEVELS/LEVEL" + arena + "/WORLDS.PS2");
    test::assetOrSkip("audio/COMMON.vbk");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName(stage)));
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    PlayOptions options;
    options.welcome = false;
    options.position = stage == "E1" ? Vec3{0.25f, 5.12f, -175.57f} : Vec3{-21.75f, 5.04f, -421.0f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.portals().size() == 1);
    REQUIRE(scene.portals().portal(0).destination->name == arena);
    // Award an observable stage gain before entering its real exit portal.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
    auto& stageSave = const_cast<PlayerActor*>(scene.actor(0))->save();
    stageSave.gold += 250;
    stageSave.progress().experience += 500;
    bool heardFlame = false;
    s32 departing = 0;
    PlayOutcome outcome = PlayOutcome::Running;
    std::array<f32, 1600> samples{};
    for (s32 tick = 0; tick < 900 && outcome == PlayOutcome::Running; ++tick) {
        outcome = scene.update(1.0 / 60.0, {});
        heardFlame |= scene.exitFlameOn();
        if (scene.leaving()) {
            ++departing;
            CHECK_FALSE(scene.exitFlameOn()); // S_TUNNEL must not retain S_EXITFLAME
        }
        mixer.mix(samples);
        sounds.update();
    }
    REQUIRE(heardFlame);
    // The two-second transition runs from the exit's first tick.
    REQUIRE(departing >= 118);
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(scene.destination().name == arena);
    REQUIRE(scene.destination().index == 1);
    REQUIRE_FALSE(scene.destination().isTower()); // no after-level tally/shop interlude
    const auto stageResults = scene.levelResults();
    REQUIRE(stageResults.size() == 1);
    auto travelers = scene.party();
    REQUIRE(travelers.front().resultsCheckpoint);
    scene.close();
    REQUIRE(world.load(device, root, *levels.byName(arena)));
    REQUIRE(scene.open(device, context, world, travelers));
    // Native boss scene creation must not replace the preceding stage's baseline.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
    auto& bossSave = const_cast<PlayerActor*>(scene.actor(0))->save();
    bossSave.gold += 175;
    bossSave.progress().experience += 900;
    const auto bossResults = scene.levelResults();
    REQUIRE(bossResults.size() == 1);
    CHECK(bossResults.front().totals[0] == stageResults.front().totals[0] + 175);
    CHECK(bossResults.front().totals[1] == stageResults.front().totals[1]);
    CHECK(bossResults.front().totals[2] == stageResults.front().totals[2] + 900);
    travelers = scene.party();
    scene.close();
    REQUIRE(world.load(device, root));
    REQUIRE(scene.open(device, context, world, travelers));
    travelers = scene.party();
    REQUIRE_FALSE(travelers.front().resultsCheckpoint);
    scene.close();
    REQUIRE(world.load(device, root, *levels.byName(stage)));
    REQUIRE(scene.open(device, context, world, travelers));
    CHECK(scene.levelResults().front().totals == std::array<s32, 3>{0, 0, 0});
    scene.close();
}

TEST_CASE("in the fields a key opens a chest, which gives up what it held",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().inventory.keys = 1;
    PlayOptions options;
    options.welcome = false;
    // Beside the first chest a lone player sees, which holds a potion picked at random.
    options.position = Vec3{13.2f, 10.2f, -59.0f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save, 3}};
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.chests().size() == 28);
    REQUIRE(scene.gates().size() == 2);
    REQUIRE(scene.traps().size() == 25);
    const PlayScene::Inputs still{};
    const Inventory& carried = scene.actor(0)->save().progress().inventory;
    for (s32 i = 0; i < 400 && carried.potions.empty(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(carried.keys == 0);           // spent on the lock
    REQUIRE(carried.potions.size() == 1); // what the chest held, reached by touching it
    // Emptied, that chest has gone; the others stand in the way, nobody inside their boxes.
    bool opened = false;
    for (usize i = 0; i < scene.chests().size(); ++i) {
        const Chests::Chest& chest = scene.chests().chest(i);
        opened = opened || (chest.state == Chests::kOpen && chest.gone);
        if (chest.shown && !chest.gone) {
            REQUIRE(chest.box.pushOut(scene.actor(0)->position(), scene.actor(0)->radius()) ==
                    scene.actor(0)->position());
        }
    }
    REQUIRE(opened);
    // The party comes back out with what it gathered, each member still tied to its slot.
    const std::vector<PartyMember> after = scene.party();
    REQUIRE(after.size() == 1);
    REQUIRE(after[0].slot == std::optional<usize>{3});
    REQUIRE(after[0].save.progress().inventory.potions.size() == 1);
    scene.close();

    // Walking into it opens it just the same, and nobody walking about ends up inside it.
    s32 openedWalking = 0;
    for (s32 heading = 0; heading < 8; ++heading) {
        CharacterSave walker;
        walker.name = "AB";
        walker.progress().inventory.keys = 1;
        options.position = Vec3{10.7f, 10.2f, -60.5f}; // open ground a few steps off
        const std::vector<PartyMember> alone{PartyMember{0, walker}};
        REQUIRE(scene.open(device, context, world, alone, options));
        PlayScene::Inputs walking{};
        const f32 angle = static_cast<f32>(heading) * 0.7853982f;
        walking[0].move.direction = Vec2{std::cos(angle), std::sin(angle)};
        walking[0].move.magnitude = 1.0f;
        for (s32 i = 0; i < 240; ++i) {
            scene.update(1.0 / 60.0, walking);
            const PlayerActor& walkerNow = *scene.actor(0);
            for (const Obstacle& box : scene.chests().obstacles()) {
                const Vec3 out = box.pushOut(walkerNow.position(), walkerNow.radius());
                REQUIRE(glm::length(out - walkerNow.position()) < 0.5f);
            }
        }
        openedWalking += scene.actor(0)->save().progress().inventory.keys == 0 ? 1 : 0;
        scene.close();
    }
    REQUIRE(openedWalking >= 1);
}

TEST_CASE("in the fields harm is the level's own: help is given, barrels break, the fallen wait",
          "[game][screens][scene-fixture-baseline][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::assetOrSkip("TEXT/english.rom");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.level()->tuning.trapDamage == 0.5f);
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.gold = 40;
    save.progress().health = 300;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{13.2f, 10.2f, -59.0f}; // against the locked chest, with no key
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save, 3}};
    REQUIRE(scene.open(device, context, world, party, options));
    // Its spikes do half what their record says, as the level scales them.
    bool spikes = false;
    for (usize i = 0; i < scene.traps().size(); ++i) {
        spikes = spikes || scene.traps().trap(i).damage == 10.0f;
    }
    REQUIRE(spikes);
    REQUIRE(scene.barrels().size() > 40);
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 300 && !scene.help().showing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // Refused, the chest has the party told what it wants, once.
    REQUIRE(scene.help().showing());
    REQUIRE(scene.help().id() == HelpMessages::kChestNeedsKey);
    REQUIRE(scene.help().lines().size() == 2);
    REQUIRE(scene.actor(0)->save().helpSeen == std::vector<s32>{HelpMessages::kChestNeedsKey});

    // A blast breaks the barrels about it; the one by the first field gives up its keys,
    // three of them as one ring (the original's container opening finds the KEYRING row).
    usize holder = scene.barrels().size();
    for (usize i = 0; i < scene.barrels().size(); ++i) {
        const Breakables::Barrel& barrel = scene.barrels().barrel(i);
        if (barrel.kind == BreakableStrike::Kind::Holding && barrel.shown &&
            std::abs(barrel.figure.position().x + 42.8f) < 0.5f) {
            holder = i;
        }
    }
    REQUIRE(holder < scene.barrels().size());
    const usize lying = world.placedItems().size();
    const Vec3 at = scene.barrels().barrel(holder).figure.position();
    scene.blast(at, 3.0f, 30.0f);
    REQUIRE_FALSE(scene.barrels().standing(holder));
    REQUIRE(world.placedItems().size() == lying + 1);
    REQUIRE(world.placedItems().item(lying).name == "KEYRING");
    REQUIRE(scene.actor(0)->save().health() == 300); // far from it

    // Hurt, the character loses health; with none left it falls, and its box says where it
    // waits. The party goes on without what the level gave it.
    ClassDataSet classes;
    REQUIRE(classes.load(root / "PDATA"));
    const ClassStats* stats = classes.stats(save.character);
    REQUIRE(stats != nullptr);
    const f32 remaining = static_cast<f32>(save.health()) - (100.0f * world.level()->tuning.damage -
                                                             armorDefense(*stats, save.progress()));
    scene.hurtPlayer(0, 100.0f, HurtKind::Blow);
    REQUIRE(scene.actor(0)->save().health() == std::lround(remaining));
    REQUIRE(scene.runtime(0) != nullptr);
    REQUIRE(static_cast<f32>(scene.actor(0)->save().health()) + scene.runtime(0)->healthFraction ==
            Approx(remaining));
    REQUIRE_FALSE(scene.fallen(0));
    const auto white = world.powerups().textures.find("AAAWHITE");
    REQUIRE(white);
    const Texture* flash = &world.powerups().textures.texture(device, *white);
    const auto flashes = [&] {
        device.draws.clear();
        scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
        return std::ranges::any_of(device.draws, [&](const test::RecordedDraw& draw) {
            return draw.state.maskedTexture == flash;
        });
    };
    CHECK(flashes());
    for (s32 i = 0; i < 4; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    CHECK_FALSE(flashes());
    scene.hurtPlayer(0, 500.0f, HurtKind::Burn);
    REQUIRE(scene.fallen(0));
    scene.hurtPlayer(0, 500.0f, HurtKind::Burn); // the fallen are past hurting
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 i = 0; i < 1200 && outcome == PlayOutcome::Running; ++i) {
        outcome = scene.update(1.0 / 60.0, still);
    }
    REQUIRE(outcome == PlayOutcome::Travel); // a wiped party goes back to the tower
    REQUIRE(scene.destination().isTower());
    const std::vector<PartyMember> after = scene.party();
    REQUIRE(after.size() == 1);
    REQUIRE(after[0].fallen);
    REQUIRE(after[0].slot == std::optional<usize>{3});
    REQUIRE(after[0].save.health() == 300); // as it came in
    REQUIRE(after[0].save.helpSeen == std::vector<s32>{HelpMessages::kChestNeedsKey});
    scene.close();
}

TEST_CASE("a fallen player's keys lie where they fell for the rest of the party",
          "[game][screens][keys][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    for (const s32 keys : {1, 3}) {
        CAPTURE(keys);
        CharacterSave save;
        save.name = "AB";
        save.progress().health = 300;
        save.progress().inventory.keys = keys;
        PlayOptions options;
        options.welcome = false;
        options.position = Vec3{-36.2f, 26.5f, -125.3f}; // the death scenario's open ground
        PlayScene scene;
        const std::vector<PartyMember> party{PartyMember{0, save, 3}};
        REQUIRE(scene.open(device, context, world, party, options));
        const usize lying = world.placedItems().size();
        const PlayScene::Inputs still{};
        scene.hurtPlayer(0, 5000.0f, HurtKind::Burn);
        REQUIRE(scene.fallen(0));
        for (s32 i = 0; i < 600 && world.placedItems().size() == lying; ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE(world.placedItems().size() == lying + 1);
        const PlacedItems::Item& dropped = world.placedItems().item(lying);
        CHECK(dropped.name == (keys == 1 ? "KEY" : "KEYRING"));
        CHECK(dropped.value == keys);
        CHECK(glm::distance(Vec2{dropped.position.x, dropped.position.z}, Vec2{-36.2f, -125.3f}) <
              1.0f);
        CHECK(scene.actor(0)->save().progress().inventory.keys == 0);
        // Its save still goes back to how it came in.
        CHECK(scene.party()[0].save.progress().inventory.keys == keys);
        scene.close();
    }
}

TEST_CASE("the fallen are asked to wait in the tower or quit, and the last to quit ends the game",
          "[game][screens][tower-prompt][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave first;
    first.name = "AB";
    first.progress().health = 300;
    CharacterSave second = first;
    second.name = "CD";
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{-36.2f, 26.5f, -125.3f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, first, 3}, PartyMember{1, second, 2}};
    REQUIRE(scene.open(device, context, world, party, options));
    PlayScene::Inputs still{};
    const auto fall = [&](s32 player) {
        scene.hurtPlayer(player, 5000.0f, HurtKind::Burn);
        for (s32 i = 0; i < 600 && !scene.status(player).inTower; ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE(scene.status(player).inTower);
    };
    // The first falls: asked, and answers that it waits in the tower.
    fall(0);
    CHECK(scene.status(0).towerPrompt);
    PlayScene::Inputs wait{};
    wait[0].menu.select = true;
    scene.update(1.0 / 60.0, wait);
    CHECK_FALSE(scene.status(0).towerPrompt);
    CHECK(scene.status(0).inTower);
    CHECK(scene.party().size() == 2);
    // The second falls and quits: out of the party; with one still waiting, the game goes on.
    fall(1);
    PlayScene::Inputs quit{};
    quit[1].menu.back = true;
    scene.update(1.0 / 60.0, quit);
    CHECK_FALSE(scene.status(1).active);
    REQUIRE(scene.party().size() == 1);
    CHECK(scene.party()[0].player == 0);
    scene.close();

    // Alone, a player who quits ends the game (game_main's no active players).
    PlayScene alone;
    REQUIRE(alone.open(device, context, world, std::vector<PartyMember>{party[0]}, options));
    alone.hurtPlayer(0, 5000.0f, HurtKind::Burn);
    for (s32 i = 0; i < 600 && !alone.status(0).towerPrompt; ++i) {
        alone.update(1.0 / 60.0, still);
    }
    REQUIRE(alone.status(0).towerPrompt);
    PlayScene::Inputs leave{};
    leave[0].menu.back = true;
    PlayOutcome outcome = alone.update(1.0 / 60.0, leave);
    for (s32 i = 0; i < 600 && outcome == PlayOutcome::Running; ++i) {
        outcome = alone.update(1.0 / 60.0, still);
    }
    CHECK(outcome == PlayOutcome::GameOver);
    alone.close();
}

TEST_CASE("spikes make whoever they catch flinch where they stand",
          "[game][screens][scene-fixture-baseline][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 400;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{-36.2f, 26.5f, -125.3f}; // on a bed of spikes
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    scene.setCheats(0, PlayScene::ConsoleCheats{.noTarget = true});
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 600 && scene.actor(0)->save().health() == 400; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.enemyMissiles().count() == 0);
    REQUIRE(scene.enemyMissiles().burstCount() == 0);
    ClassDataSet classes;
    REQUIRE(classes.load(root / "PDATA"));
    const ClassStats* stats = classes.stats(save.character);
    REQUIRE(stats != nullptr);
    REQUIRE(world.level() != nullptr);
    constexpr f32 kSpikeDamage = 20;
    const f32 remaining =
        static_cast<f32>(save.health()) -
        (kSpikeDamage * world.level()->tuning.trapDamage * world.level()->tuning.damage -
         armorDefense(*stats, save.progress()));
    REQUIRE(scene.actor(0)->save().health() == std::lround(remaining));
    REQUIRE(scene.runtime(0) != nullptr);
    REQUIRE(static_cast<f32>(scene.actor(0)->save().health()) + scene.runtime(0)->healthFraction ==
            Approx(remaining));
    // The tick after, the body flinches, and pushing the stick moves it nowhere until it is
    // over; then it walks off.
    PlayScene::Inputs walking{};
    walking[0].move.direction = Vec2{1.0f, 0.0f};
    walking[0].move.magnitude = 1.0f;
    scene.update(1.0 / 60.0, walking);
    REQUIRE(scene.animator(0) != nullptr);
    // Spikes select their own logical reaction, using retail's HITREACT sequence.
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::SpikeHit);
    const Vec3 struckAt = scene.actor(0)->position();
    s32 held = 0;
    while (scene.animator(0)->reacting() && held < 200) {
        REQUIRE(glm::distance(scene.actor(0)->position(), struckAt) < 0.05f);
        scene.update(1.0 / 60.0, walking);
        ++held;
    }
    REQUIRE(held > 10);
    REQUIRE(held < 200);
    for (s32 i = 0; i < 30; ++i) {
        scene.update(1.0 / 60.0, walking);
    }
    REQUIRE(glm::distance(scene.actor(0)->position(), struckAt) > 1.0f);
    scene.close();
}

TEST_CASE("a party back from a realm descends from that wing's entrance camera",
          "[game][screens][tower-return-camera][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root));
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    // The town's gate is met: a party whose realm is shut is dropped at the entrance.
    save.progress().crystals[1] = LevelTriggers::crystalsNeeded(1);
    PartyMember member{0, save};
    member.fallen = true; // it died out there: in the tower it stands again
    const std::vector<PartyMember> party{member};
    PlayOptions back;
    back.welcome = false;
    back.arriving = true;
    back.arrivalWorld = 7; // the town realm
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, back));
    const Vec3 ring{37.8f, -6.3f, -117.5f};
    REQUIRE(glm::distance(scene.actor(0)->position(), ring) < 3.0f);
    REQUIRE_FALSE(scene.fallen(0));
    const auto marker = world.entranceCamera(1);
    REQUIRE(marker);
    REQUIRE(scene.startCamera().active());
    REQUIRE(scene.spawning());
    REQUIRE(scene.viewCamera().position == marker->position);
    REQUIRE(scene.viewCamera().yaw == marker->yaw);
    REQUIRE(scene.viewCamera().pitch == marker->pitch);
    REQUIRE(scene.viewCamera().position != world.entranceCamera()->position);
    REQUIRE(scene.viewCamera().position.y > scene.camera().camera().position.y);
    REQUIRE(glm::distance(scene.viewCamera().position, ring) < 60.0f);
    const Vec3 spawn = scene.actor(0)->position();
    scene.update(1.0 / 60.0, PlayScene::Inputs{});
    REQUIRE(scene.animator(0) != nullptr);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::Start);
    PlayScene::Inputs walking{};
    walking[0].move = MoveInput{Vec2{1, 0}, 1};
    walking[0].menu.select = true; // Standard arrival cannot be skipped by attack/confirm.
    for (s32 tick = 1; tick < StartCamera::kHoldTicks; ++tick) {
        scene.update(1.0 / 60.0, walking);
        CHECK(scene.actor(0)->position() == spawn);
    }
    REQUIRE(scene.startCamera().phase() == StartCamera::Phase::Ride);
    f32 lastY = scene.viewCamera().position.y;
    for (s32 tick = 0; tick < StartCamera::kRideTicks; ++tick) {
        scene.update(1.0 / 60.0, walking);
        CHECK(scene.actor(0)->position() == spawn);
        CHECK(scene.viewCamera().position.y <= lastY + 0.001f);
        lastY = scene.viewCamera().position.y;
    }
    CHECK_FALSE(scene.startCamera().active());
    CHECK(glm::distance(scene.viewCamera().position, scene.camera().camera().position) < 0.001f);
    scene.close();
    // At the tower's own entrance the start camera still holds and rides in.
    PlayOptions fresh;
    fresh.welcome = false;
    REQUIRE(scene.open(device, context, world, party, fresh));
    REQUIRE(scene.startCamera().active());
    CHECK(scene.viewCamera().position == world.entranceCamera()->position);
    scene.close();
    // Explicit debug/scenario positions still bypass the entrance flight.
    back.position = spawn;
    REQUIRE(scene.open(device, context, world, party, back));
    CHECK_FALSE(scene.startCamera().active());
    CHECK(scene.viewCamera().position == scene.camera().camera().position);
    scene.close();
    // A locked realm falls back as a pair: both spawn and camera use the tower entrance.
    const CharacterSave locked;
    const std::vector<PartyMember> lockedParty{PartyMember{0, locked}};
    back.position.reset();
    REQUIRE(scene.open(device, context, world, lockedParty, back));
    CHECK(scene.startCamera().active());
    CHECK(scene.viewCamera().position == world.entranceCamera()->position);
    CHECK(glm::distance(scene.actor(0)->position(), world.startPoint(0)->position) < 3);
    scene.close();
}

TEST_CASE("from the select screen the party goes back to the wing it stood in, unwelcomed",
          "[game][screens][tower-return-camera][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.unpackedRoot = root;
    // The forest's wing, whose five portals stand about start marker 5.
    constexpr u32 kForestMarker = 5;
    const s32 forest = TowerAccess::kMarkerWorlds[kForestMarker];
    const s32 forestGate = TowerAccess::kWorldGates[static_cast<usize>(forest)];
    const WorldLocator* wing = world.startPoint(kForestMarker);
    REQUIRE(wing != nullptr);
    // New characters, whose first coming to the tower Sumner welcomes.
    CharacterSave save;
    save.name = "AB";
    save.progress().crystals[static_cast<usize>(forestGate)] =
        LevelTriggers::crystalsNeeded(forestGate);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions standing;
    standing.welcome = false;
    standing.position = wing->position + Vec3{4.0f, 0.0f, -6.0f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, standing));
    // Manage Character (or a player joining) leaves the tower for the select screen; Done
    // brings the party back among the forest's portals, seen first from that wing's camera.
    const PlayOptions back = scene.reentry();
    scene.close();
    REQUIRE(scene.open(device, context, world, party, back));
    CHECK(glm::distance(scene.actor(0)->position(), wing->position) < 3.0f);
    const auto camera = world.entranceCamera(wing->next);
    REQUIRE(camera);
    REQUIRE(scene.startCamera().active());
    CHECK(scene.viewCamera().position == camera->position);
    CHECK(scene.viewCamera().position != world.entranceCamera()->position);
    // The party materialises there, and the visit goes on: no welcome follows.
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 1200 && scene.spawning(); ++i) {
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.spawning());
    CHECK(scene.intro() == PlayScene::Intro::None);
    CHECK_FALSE(scene.scroll().active());
    scene.close();
    // A party to which the forest is shut goes back to the entrance from the same spot.
    CharacterSave locked;
    locked.name = "CD";
    const std::vector<PartyMember> lockedParty{PartyMember{0, locked}};
    REQUIRE(scene.open(device, context, world, lockedParty, standing));
    const PlayOptions entrance = scene.reentry();
    scene.close();
    REQUIRE(scene.open(device, context, world, lockedParty, entrance));
    CHECK(glm::distance(scene.actor(0)->position(), world.startPoint(0)->position) < 3.0f);
    CHECK(scene.viewCamera().position == world.entranceCamera()->position);
    scene.close();
}

TEST_CASE("what the level tells the party is in the string table's language",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::assetOrSkip("TEXT/english.rom");
    const auto dir = test::scratchDirectory("play-scene-language");
    writeTextFile(dir / "fr.json", R"({"help.usekeyopenchest.1": "IL FAUT UNE CLEF"})");
    StringTable strings;
    REQUIRE(strings.load(dir, "fr", "fr"));
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{13.2f, 10.2f, -59.0f}; // against the locked chest, with no key
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 300 && !scene.help().showing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.help().id() == HelpMessages::kChestNeedsKey);
    REQUIRE(scene.help().lines() == std::vector<std::string>{"IL FAUT UNE CLEF"});
    scene.close();
}

TEST_CASE("the turbo meter climbs in play and its moves are paid for out of it",
          "[game][screens][assets][native-guard]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root));
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    PartyMember member{0, save};
    member.turbo = 99.0f;
    const std::vector<PartyMember> party{member};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{3.0f, 2.0f, -20.0f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.turboMeter(0) != nullptr);
    REQUIRE(scene.turboMeter(3) == nullptr);
    const PlayScene::Inputs still{};
    // It fills two points a second, its shown level chasing; full, the box glows.
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.turboMeter(0)->held() == TurboMeter::kFull);
    REQUIRE(scene.turboMeter(0)->shown() == TurboMeter::kFull);
    REQUIRE(scene.turboMeter(0)->flash() == TurboMeter::Flash::Glow);
    const StatusBoxView view = scene.status(0);
    REQUIRE(view.turbo.has_value());
    REQUIRE(view.turbo->front == Color::rgba(255, 0, 0));
    REQUIRE_FALSE(scene.status(2).turbo.has_value());

    // Drive the actual configurable reader: B held as A goes down buys the greater attack.
    Input physical;
    PlayerControlReader reader;
    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::B)] = true;
    physical.setPad(0, pad);
    reader.read(physical, config.play, false, 0, 1.0f / 60.0f);
    physical.beginPoll();
    pad.buttons[static_cast<usize>(PadButton::A)] = true;
    physical.setPad(0, pad);
    const PlayButtons buttons = reader.read(physical, config.play, false, 0, 1.0f / 60.0f);
    PlayScene::Inputs strike{};
    strike[0].turbo = buttons.turbo;
    strike[0].defendPressed = buttons.defendPressed;
    strike[0].attack = buttons.attack;
    strike[0].turboAttackPressed = buttons.turboAttackPressed;
    scene.update(1.0 / 60.0, strike);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::TurboFull);
    // It is paid for as its first strike is made, which sets its harm going.
    for (s32 i = 0; i < 300 && scene.animator(0)->turboing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.animator(0)->turboing());
    REQUIRE(scene.turboMeter(0)->held() < 5.0f);
    // fn_80088938 only guards on S_DEFEND's edge. A failed turbo chord
    // with an already-held turbo button still accepts its ordinary attack.
    scene.update(1.0 / 60.0, strike);
    REQUIRE_FALSE(scene.animator(0)->guarding());
    REQUIRE(scene.animator(0)->throwing());
    scene.close();

    // Two fifths buys the lesser attack; a twentieth, a shove, which runs it down.
    member.turbo = 45.0f;
    const std::vector<PartyMember> again{member};
    REQUIRE(scene.open(device, context, world, again, options));
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const f32 before = scene.turboMeter(0)->held();
    scene.update(1.0 / 60.0, strike);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::TurboStrong);
    for (s32 i = 0; i < 300 && scene.animator(0)->turboing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.turboMeter(0)->held() < before - TurboMeter::kStrongCost + 0.1f);
    REQUIRE(scene.turboMeter(0)->held() > before - TurboMeter::kStrongCost - 0.1f);
    // Pressing turbo by itself begins one guard; the charge button is the charge's.
    PlayScene::Inputs holding{};
    holding[0].turbo = true;
    holding[0].defendPressed = true;
    scene.update(1.0 / 60.0, holding);
    REQUIRE_FALSE(scene.animator(0)->turboing());
    REQUIRE(scene.animator(0)->guarding());
    for (s32 i = 0; i < 60 && scene.animator(0)->guarding(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // Experience won feeds the meter.
    const f32 fed = scene.turboMeter(0)->held();
    scene.awardExperience(0, 400);
    REQUIRE(scene.turboMeter(0)->held() > fed + 9.9f);
    REQUIRE(scene.actor(0)->save().experience() == 400);
    PlayScene::Inputs tap{};
    tap[0].chargePressed = true;
    const f32 left = scene.turboMeter(0)->held();
    REQUIRE(left >= TurboMeter::kShoveFrom);
    scene.update(1.0 / 60.0, tap);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::Shove);
    for (s32 i = 0; i < 20; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.turboMeter(0)->held() < left - 4.0f);
    scene.close();
}

TEST_CASE("in the fields a turbo attack breaks what is about it, a charge rams, a guard blocks",
          "[game][screens][assets][native-guard]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::assetOrSkip("TEXT/english.rom");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 400;
    PartyMember member{0, save};
    member.turbo = 60.0f;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{13.8f, 0.2f, 1.2f}; // four units from the barrel by the start
    options.yaw = kPi;                          // and facing it
    PlayScene scene;
    const std::vector<PartyMember> party{member};
    REQUIRE(scene.open(device, context, world, party, options));
    usize barrel = scene.barrels().size();
    for (usize i = 0; i < scene.barrels().size(); ++i) {
        const Vec3 at = scene.barrels().barrel(i).figure.position();
        if (scene.barrels().standing(i) && std::abs(at.x - 13.8f) < 0.5f &&
            std::abs(at.z + 2.8f) < 0.5f) {
            barrel = i;
        }
    }
    REQUIRE(barrel < scene.barrels().size());
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // The lesser turbo attack: owed until its strike is made, then its burst, half a second
    // on, breaks the barrel four units off.
    PlayScene::Inputs strike{};
    strike[0].turbo = true;
    strike[0].attack = true;
    strike[0].turboAttackPressed = true;
    const f32 before = scene.turboMeter(0)->held();
    scene.update(1.0 / 60.0, strike);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::TurboStrong);
    bool struck = false;
    f32 darkest = 0.0f;
    f32 brightest = 0.0f;
    for (s32 i = 0; i < 300 && scene.barrels().standing(barrel); ++i) {
        scene.update(1.0 / 60.0, still);
        struck = struck || scene.strikes().count() > 0;
        darkest = std::min(darkest, world.ambientOffset());
        brightest = std::max(brightest, scene.runtime(0)->glow.level());
    }
    REQUIRE(struck);
    // The striker blazes against the dark it brings (PlyrSfxDoDamage's pulse of 2).
    REQUIRE(brightest == BodyGlow::kStrike);
    // Its name was announced as it came out, and the party carries that on with it, so that
    // it is not said again next level.
    REQUIRE(scene.help().id() == 57);
    REQUIRE(scene.help().lines() == std::vector<std::string>{"FIRE ARC"});
    REQUIRE(scene.party()[0].helpHeard == std::vector<s32>{57});
    REQUIRE(darkest < -0.39f); // the level goes dark while the move comes out
    REQUIRE(darkest > -0.41f);
    REQUIRE(world.lighting().ambient.x < world.level()->ambient);
    REQUIRE_FALSE(scene.barrels().standing(barrel));
    REQUIRE(scene.turboMeter(0)->held() < before - TurboMeter::kStrongCost + 3.0f);
    REQUIRE(scene.actor(0)->save().health() == 400); // its own burst does it no harm
    for (s32 i = 0; i < 240; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(world.ambientOffset() == 0.0f); // and light again once it is over
    REQUIRE(scene.runtime(0)->glow.level() == 0.0f);
    scene.close();

    // A charge rushes on with no hand on the stick, faster than a run could, and what it runs
    // into is struck.
    member.turbo = 50.0f;
    const std::vector<PartyMember> again{member};
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    REQUIRE(scene.open(device, context, world, again, options));
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const Vec3 from = scene.actor(0)->position();
    const s32 whole = scene.barrels().barrel(barrel).health;
    PlayScene::Inputs tap{};
    tap[0].chargePressed = true;
    scene.update(1.0 / 60.0, tap);
    REQUIRE(scene.animator(0)->shoving());
    for (s32 i = 0; i < 120 && scene.animator(0)->shoving(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const Vec3 to = scene.actor(0)->position();
    REQUIRE(from.z - to.z > 1.5f); // it went at the barrel, which stopped it
    REQUIRE(scene.barrels().barrel(barrel).health < whole);
    scene.close();

    // A guard protects while DEFEND2 is active, not forever while turbo is held.
    // Native input uses S_DEFEND's edge and completes DEFEND1/2/R once.
    member.turbo = 0.0f;
    const std::vector<PartyMember> third{member};
    options.position = Vec3{-36.2f, 26.5f, -125.3f};
    REQUIRE(scene.open(device, context, world, third, options));
    scene.setCheats(0, PlayScene::ConsoleCheats{.noTarget = true});
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    PlayScene::Inputs guard{};
    guard[0].turbo = true;
    guard[0].defendPressed = true;
    scene.update(1.0 / 60.0, guard);
    guard[0].defendPressed = false;
    for (s32 i = 0; i < 600 && !scene.animator(0)->defending(); ++i) {
        scene.update(1.0 / 60.0, guard);
    }
    REQUIRE(scene.animator(0)->defending());
    const s32 guardedFrom = scene.actor(0)->save().health();
    scene.hurtPlayer(0, 10.0f, HurtKind::Blow);
    CHECK(scene.actor(0)->save().health() == guardedFrom);
    ClassDataSet classes;
    REQUIRE(classes.load(root / "pdata"));
    const auto* stats = classes.stats(save.character);
    REQUIRE(stats != nullptr);
    AnimationSet actions;
    REQUIRE(actions.load(root / "PLAYERS/WAR/ANIM"));
    const auto warrior = actions.find("WAR");
    REQUIRE(warrior);
    const auto& tree = actions.tree(*warrior);
    const auto defend = tree.findSequence("DEFEND2");
    REQUIRE(defend);
    const f32 duration = std::max(0.25f, 0.2f * armorDefense(*stats, save.progress()));
    CHECK(scene.animator(0)->player().secondsPerFrame() ==
          Approx(static_cast<f32>(tree.sequences[*defend].frameRate) / 900.0f * duration));
    for (s32 i = 0; i < 600; ++i) {
        scene.update(1.0 / 60.0, guard);
    }
    REQUIRE_FALSE(scene.animator(0)->defending());
    REQUIRE(scene.actor(0)->save().health() < guardedFrom);
    scene.close();
}

TEST_CASE("in hurt mode a player's blow on another comes from somewhere, so a guard halves it",
          "[game][screens][assets][player-attacks][hurt-mode]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    GameConfig config;
    config.multiplayer.mode = MultiplayerMode::Hurt;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    constexpr s32 kStriker = 3;
    constexpr s32 kStruck = 1;
    CharacterSave striker;
    striker.progress().fightAdd = static_cast<f32>(kMaxStat); // a blow well past the armour
    CharacterSave struck;
    struck.progress().health = 2000;
    struck.progress().armorAdd = static_cast<f32>(kMaxStat); // the longest guard
    const std::array party{PartyMember{kStriker, striker}, PartyMember{kStruck, struck}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    // Open ground by the start: the striker on the spot facing east, the struck a pace east of
    // it facing back.
    REQUIRE(scene.relocate(Vec3{18.8f, 0.2f, 0.7f}));
    REQUIRE(scene.noclipMove(kStriker, Vec3{0}, kPi * 0.5f));
    REQUIRE(scene.noclipMove(kStruck, Vec3{0}, -kPi * 0.5f));
    const auto health = [&] {
        const PlayerRuntime& runtime = *scene.runtime(kStruck);
        return static_cast<f32>(runtime.actor.save().health()) + runtime.healthFraction;
    };
    std::vector<f32> open;
    std::vector<f32> guarded;
    for (s32 frame = 0; frame < 60 * 30 && (open.empty() || guarded.empty()); ++frame) {
        PlayScene::Inputs input{};
        input[kStriker].attack = true;
        input[kStruck].turbo = true;
        input[kStruck].defendPressed = !scene.animator(kStruck)->guarding();
        const bool raised = scene.animator(kStruck)->defending();
        const f32 before = health();
        REQUIRE(scene.update(1.0 / 60.0, input) == PlayOutcome::Running);
        if (const f32 taken = before - health(); taken > 0) {
            (raised && scene.animator(kStruck)->defending() ? guarded : open).push_back(taken);
        }
    }
    REQUIRE_FALSE(open.empty());
    REQUIRE_FALSE(guarded.empty());
    // A blow from nowhere in particular would have been taken whole by the guard.
    CHECK(guarded.front() == Approx(open.front() * 0.5f));
    scene.close();
}

TEST_CASE("every class has its turbo attacks: they show, strike and are paid for",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("PLAYERS/WAR/SFXBLU/ANIM.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root));
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{3.0f, 2.0f, -20.0f};
    const PlayScene::Inputs still{};
    PlayScene::Inputs strike{};
    strike[0].turbo = true;
    strike[0].attack = true;
    strike[0].turboAttackPressed = true;
    for (s32 character = 0; character < 16; ++character) {
        for (const bool full : {false, true}) {
            CAPTURE(classCode(character), full);
            CharacterSave save;
            save.name = "AB";
            save.character = character;
            PartyMember member{0, save};
            member.turbo = full ? 100.0f : 60.0f;
            const std::vector<PartyMember> party{member};
            PlayScene scene;
            REQUIRE(scene.open(device, context, world, party, options));
            for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
                scene.update(1.0 / 60.0, still);
            }
            REQUIRE(scene.animator(0) != nullptr); // the class's figure was built
            const f32 before = scene.turboMeter(0)->held();
            scene.update(1.0 / 60.0, strike);
            REQUIRE(scene.animator(0)->action() == (full ? PlayerAnimator::Action::TurboFull
                                                         : PlayerAnimator::Action::TurboStrong));
            usize strikes = 0;
            usize effects = 0;
            for (s32 i = 0; i < 600 && scene.animator(0)->turboing(); ++i) {
                scene.update(1.0 / 60.0, still);
                strikes = std::max(strikes, scene.strikes().count());
                effects = std::max(effects, scene.effects().count());
            }
            REQUIRE_FALSE(scene.animator(0)->turboing());
            REQUIRE(strikes >= 1);
            REQUIRE(effects >= 1); // its own trees, or those of the class it shadows
            const f32 cost = full ? TurboMeter::kFullCost : TurboMeter::kStrongCost;
            REQUIRE(scene.turboMeter(0)->held() < before - cost + 8.0f);
            scene.close();
        }
    }
}

TEST_CASE("the archer's lesser turbo attack lets fly volleys of her own arrows",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("PLAYERS/ARC/SFXBLU/ANIM.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root));
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.character = 3;
    PartyMember member{0, save};
    member.turbo = 60.0f;
    const std::vector<PartyMember> party{member};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{3.0f, 2.0f, -20.0f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    PlayScene::Inputs strike{};
    strike[0].turbo = true;
    strike[0].attack = true;
    strike[0].turboAttackPressed = true;
    scene.update(1.0 / 60.0, strike);
    usize most = 0;
    bool emptyHanded = false;
    for (s32 i = 0; i < 600 && scene.animator(0)->turboing(); ++i) {
        scene.update(1.0 / 60.0, still);
        most = std::max(most, scene.missiles().count());
        emptyHanded = emptyHanded || !scene.weaponHeld(0);
    }
    REQUIRE(most >= 6);   // two streams, a shot every two and a quarter frames for ten
    REQUIRE(emptyHanded); // the move hides what she holds for most of its length
    REQUIRE(scene.weaponHeld(0));
    scene.close();
}

TEST_CASE("walking into a grunt deals automatic melee damage without firing equipped ammunition",
          "[game][screens][automatic-melee-scene][autoattack][combat-settings][assets]") {
    const bool enabled = GENERATE(true, false);
    const bool characterEnabled = GENERATE(true, false);
    const u32 weapon = GENERATE(damage::kSuperShot, damage::kHammer);
    // Exercise both partial-stick walking and full-stick running through the real scene.
    const f32 magnitude = weapon == damage::kSuperShot ? 0.5f : 1.0f;
    CAPTURE(enabled, characterEnabled, weapon, magnitude);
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
    save.name = "AUTO";
    save.autoAttack = characterEnabled;
    save.progress().inventory.addPowerup(powerup::kWeapon, weapon, 7, -1);
    // Prevent the control case's enemy blows from interrupting its approach. This
    // armour neither reflects damage nor harms anything touching the player.
    save.progress().inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0, -1);
    constexpr s32 kPlayer = 3; // controller identity differs from the sole runtime index
    const std::array party{PartyMember{kPlayer, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{18.8f, 0.2f, 0.7f};
    options.yaw = kPi * 0.5f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 frame = 0; frame < 400 && awaitingEntrance(scene); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    // Change the live settings after opening, as the pause menu does: no level reload.
    REQUIRE_FALSE(config.combat.autoMelee);
    config.combat.autoMelee = enabled;
    REQUIRE(scene.actor(0) == nullptr);
    REQUIRE(scene.actor(kPlayer));
    REQUIRE(scene.animator(kPlayer));
    const auto& actor = *scene.actor(kPlayer);
    const Vec3 start = actor.position();
    const Vec3 goal = start + Vec3{4.5f, 0, 0};
    for (s32 step = 0; step <= 6; ++step) {
        const Vec3 point = glm::mix(start, goal, static_cast<f32>(step) / 6.0f);
        REQUIRE(world.collision().floorAt(point, 0.25f, 0.25f));
        for (usize i = 0; i < scene.barrels().size(); ++i) {
            if (scene.barrels().standing(i)) {
                const auto& barrel = scene.barrels().barrel(i);
                const Vec3 offset = barrel.figure.position() - point;
                REQUIRE(std::hypot(offset.x, offset.z) - barrel.radius > actor.reach() + 2.0f);
            }
        }
    }
    auto& enemies = scene.enemies();
    REQUIRE(enemies.within(start, 8).empty());
    REQUIRE(scene.generators().within(start, 8).empty());
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = goal;
    spawn.direction = Vec3{-1, 0, 0};
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    const f32 health = enemies.healthOf(*enemy);
    REQUIRE(health > 0);
    REQUIRE(enemies.kindOf(*enemy) == kGruntKind);
    REQUIRE(glm::distance(start, enemies.positionOf(*enemy)) - enemies.radiusOf(*enemy) >
            actor.reach() + 1.0f);
    REQUIRE(scene.missiles().count() == 0);
    bool melee = false;
    f32 mostTravel = 0;
    f32 closestGap = 100;
    for (s32 frame = 0; frame < 120 && enemies.healthOf(*enemy) == health; ++frame) {
        const Vec3 toward = enemies.positionOf(*enemy) - actor.position();
        const f32 heading = std::atan2(toward.x, toward.z) - scene.viewCamera().yaw;
        PlayScene::Inputs input{};
        input[kPlayer].move = MoveInput{Vec2{std::sin(heading), std::cos(heading)}, magnitude};
        REQUIRE_FALSE(input[kPlayer].attack);
        REQUIRE_FALSE(input[kPlayer].strafe);
        REQUIRE(scene.update(1.0 / 60.0, input) == PlayOutcome::Running);
        melee |= scene.animator(kPlayer)->meleeing();
        mostTravel = std::max(mostTravel, glm::distance(actor.position(), start));
        closestGap =
            std::min(closestGap, glm::distance(actor.position(), enemies.positionOf(*enemy)) -
                                     enemies.radiusOf(*enemy));
        CHECK(scene.missiles().count() == 0);
    }
    CAPTURE(actor.position().x, actor.position().z, enemies.healthOf(*enemy), closestGap,
            mostTravel, melee);
    REQUIRE(mostTravel > 0.25f);
    REQUIRE(closestGap < actor.reach() + 1.0f);
    CHECK(melee == (enabled && characterEnabled));
    CHECK((enemies.healthOf(*enemy) < health) == (enabled && characterEnabled));
    const auto* ammunition = actor.save().progress().inventory.powerup(powerup::kWeapon, weapon);
    REQUIRE(ammunition);
    CHECK(ammunition->charge == 7);
}

TEST_CASE("the strong attack is a strong throw; experience is scaled and a kill feeds the meter",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{18.8f, 0.2f, 0.7f}; // clear of the start area's barrel
    options.yaw = 0.5f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    const PlayerActor* actor = scene.actor(0);
    REQUIRE(actor != nullptr);
    REQUIRE(actor->position().x == Approx(options.position->x));
    REQUIRE(actor->position().z == Approx(options.position->z));
    REQUIRE(world.collision().floorAt(actor->position(), 0.1f, 0.1f).has_value());
    // Isolate the throw from close targets: facing-aware melee selection remains
    // separate work, so looking away from a nearby barrel is not a precondition.
    constexpr f32 kHeldSwingMargin = 2.0f; // PlayerMotion: one for the swing, one held
    const f32 meleeReach = actor->reach() + kHeldSwingMargin;
    bool checkedStartBarrel = false;
    for (usize i = 0; i < scene.barrels().size(); ++i) {
        if (!scene.barrels().standing(i)) {
            continue;
        }
        const auto& barrel = scene.barrels().barrel(i);
        const Vec3 offset = barrel.figure.position() - actor->position();
        const f32 gap = std::hypot(offset.x, offset.z) - barrel.radius;
        CAPTURE(i, barrel.instance, gap, meleeReach);
        REQUIRE(gap > meleeReach);
        if (barrel.instance == 319) {
            REQUIRE(gap == Approx(5.151435f));
            checkedStartBarrel = true;
        }
    }
    REQUIRE(checkedStartBarrel);
    for (const auto& target : scene.enemies().targets()) {
        const Vec3 offset = target.base - actor->position();
        REQUIRE(std::hypot(offset.x, offset.z) - target.radius > meleeReach);
    }
    REQUIRE(scene.generators().within(actor->position(), meleeReach).empty());
    PlayScene::Inputs strong{};
    strong[0].strongAttack = true;
    scene.update(1.0 / 60.0, strong);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::StrongThrow);
    f32 largest = 0.0f;
    f32 hardest = 0.0f;
    for (s32 i = 0; i < 400 && scene.animator(0)->strongThrowing(); ++i) {
        scene.update(1.0 / 60.0, still);
        for (usize m = 0; m < scene.missiles().count(); ++m) {
            largest = std::max(largest, scene.missiles().missile(m).scale);
            hardest = std::max(hardest, scene.missiles().missile(m).damage);
        }
    }
    REQUIRE(largest == 2.0f);
    REQUIRE(hardest >= 2.0f * PlayerMissiles::kLeastDamage);
    REQUIRE(scene.turboMeter(0)->held() > 0.0f); // it costs the meter nothing

    // G1 gives 2.85 times what is won; a kill's share of that goes to the meter.
    REQUIRE(world.level()->tuning.experience == Catch::Approx(2.85f));
    const f32 meter = scene.turboMeter(0)->held();
    scene.awardExperience(0, 100);
    REQUIRE(scene.actor(0)->save().experience() == 285);
    REQUIRE(scene.turboMeter(0)->held() == Catch::Approx(meter + 0.025f * 285.0f));
    const f32 fed = scene.turboMeter(0)->held();
    scene.awardExperience(0, 100, false); // won otherwise, it feeds nothing
    REQUIRE(scene.actor(0)->save().experience() == 570);
    REQUIRE(scene.turboMeter(0)->held() == Catch::Approx(fed));
    scene.close();
}

TEST_CASE("a level gained is announced with its number and a hundred health, and a tenth "
          "level defers its costume until the tower",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("TEXT/english.rom");
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 400;
    save.progress().experience = levelExperience(9);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{15.8f, 0.2f, 0.7f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(experienceLevel(scene.actor(0)->save().experience()) == 9);
    // Enough for the tenth: health and narration are immediate; the costume waits.
    const s32 health = scene.actor(0)->save().health();
    const auto before = scene.seatFigureDirectory(0);
    // (The fields pay experience at their own scale, so the gain may be more than one.)
    scene.awardExperience(0, levelExperience(10) - levelExperience(9) + 1, false);
    scene.update(1.0 / 60.0, still);
    const s32 gained = experienceLevel(scene.actor(0)->save().experience());
    REQUIRE(gained >= 10);
    REQUIRE(scene.actor(0)->save().health() == health + 100);
    REQUIRE(scene.help().showing());
    REQUIRE(scene.help().lines().front() == std::format("LEVEL {}", gained));
    if (before.has_value()) {
        const auto after = scene.seatFigureDirectory(0);
        REQUIRE(after.has_value());
        REQUIRE(after == before);
        REQUIRE(scene.actor(0)->save().progress().promotionPending());
    }
    // Another level, no tier: the message again, the costume kept.
    for (s32 i = 0; i < 700; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const auto tiered = scene.seatFigureDirectory(0);
    scene.awardExperience(0, levelExperience(gained + 1) - levelExperience(gained) + 1, false);
    scene.update(1.0 / 60.0, still);
    const s32 next = experienceLevel(scene.actor(0)->save().experience());
    REQUIRE(next > gained);
    REQUIRE(scene.help().lines().front() == std::format("LEVEL {}", next));
    if (next / 10 == gained / 10) {
        REQUIRE(scene.seatFigureDirectory(0) == tiered);
    }
    scene.close();
}

TEST_CASE("after every update no one holds more than 9999 health, whatever raised it",
          "[game][screens][health-limit][assets]") {
    // The status box puts anything over 9999 back each frame (write_health_and_items,
    // 0x8007516C), past a level's hundred (AddExp, 0x80076400) or a healed blow (0x80078994).
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("TEXT/english.rom");
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave top;
    top.name = "TOP";
    top.progress().experience = levelExperience(96);
    top.progress().health = kHealthLimit;
    CharacterSave fresh; // a class never played: its nought shows as a full five hundred
    fresh.name = "NEW";
    fresh.progress().experience = levelExperience(9);
    CharacterSave gilded;
    gilded.name = "GOLD";
    gilded.progress().experience = levelExperience(kMaxLevel);
    gilded.progress().health = kHealthLimit - 20;
    gilded.progress().inventory.addPowerup(powerup::kArmor, armor::kGoldInvulnerable, 0, 600);
    const std::vector<PartyMember> party{PartyMember{0, top}, PartyMember{1, fresh},
                                         PartyMember{2, gilded}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{15.8f, 0.2f, 0.7f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 800 && awaitingEntrance(scene); ++i) {
        scene.update(step, still);
        CHECK(scene.actor(2)->save().health() <= kHealthLimit);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE(scene.actor(0)->save().health() == kHealthLimit);
    REQUIRE(scene.actor(1)->save().progress().health == 0);

    // A level gained adds its hundred to the health shown, no further than the limit. (The
    // fields pay a character far above them a fraction of what is won, so the first gets more.)
    constexpr s32 kPlenty = 50000;
    scene.awardExperience(0, kPlenty, false);
    scene.awardExperience(1, levelExperience(10) - levelExperience(9) + 1, false);
    scene.update(step, still);
    REQUIRE(experienceLevel(scene.actor(0)->save().experience()) >= 97);
    REQUIRE(experienceLevel(scene.actor(1)->save().experience()) >= 10);
    CHECK(scene.actor(0)->save().health() == kHealthLimit);
    CHECK(scene.actor(1)->save().health() == kStartingHealth + 100);

    // A blast that gold invulnerability turns to healing heals up to the limit and no further.
    scene.blast(scene.actor(2)->position(), 6.0f, 1000.0f);
    for (s32 i = 0; i < 120; ++i) {
        scene.update(step, still);
        CHECK(scene.actor(2)->save().health() <= kHealthLimit);
    }
    CHECK(scene.actor(2)->save().health() == kHealthLimit);
    scene.close();
}

TEST_CASE("tower returns award permanent familiars with locked controls and persist the result",
          "[game][screens][promotion][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("PLAYERS/WAR/SFXYEL/ANIM.PS2");
    test::assetOrSkip("PLAYERS/VAL/SFXBLU/ANIM.PS2");
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("L1")));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave first;
    first.progress().experience = levelExperience(30);
    first.progress().promotedLevel = 29;
    CharacterSave second;
    second.character = 1;
    second.color = 1;
    second.progress().experience = levelExperience(80);
    second.progress().promotedLevel = 79;
    const std::vector<PartyMember> party{PartyMember{3, first}, PartyMember{1, second}};
    PlayOptions options;
    options.welcome = false;
    options.arrivalWorld = 7;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.promotion().active());
    REQUIRE(scene.familiarTier(3) == 0);
    REQUIRE(scene.familiarTier(1) == 1);
    PlayScene::Inputs moving{};
    moving[3].move = MoveInput{Vec2{1, 0}, 1};
    for (s32 frame = 0; frame < 500 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / 60.0, moving);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    const Vec3 start = scene.actor(3)->position();
    const auto costume = scene.seatFigureDirectory(s32{3});
    for (s32 frame = 0; frame < 359; ++frame) {
        scene.update(1.0 / 60.0, moving);
    }
    REQUIRE(scene.seatFigureDirectory(s32{3}) == costume);
    REQUIRE(scene.familiarTier(3) == 0);
    PlayScene::LocalSnapshot beforePromotion;
    REQUIRE(scene.saveLocal(beforePromotion));
    const PlayerFigure* oldFigure = scene.runtime(3)->figure.get();
    scene.update(1.0 / 60.0, moving);
    REQUIRE(scene.familiarTier(3) == 1);
    REQUIRE(scene.actor(3)->save().progress().appearanceLevel() == 30);
    REQUIRE_FALSE(scene.animator(3)->entering());
    const PlayerFigure* promotedFigure = scene.runtime(3)->figure.get();
    REQUIRE(promotedFigure != oldFigure);
    PlayScene::LocalSnapshot afterPromotion;
    REQUIRE(scene.saveLocal(afterPromotion));
    const auto uploads = device.texturesCreated;
    REQUIRE(scene.restoreLocal(beforePromotion));
    REQUIRE(scene.runtime(3)->figure.get() == oldFigure);
    REQUIRE(scene.familiarTier(3) == 0);
    scene.update(1.0 / 60.0, moving);
    REQUIRE(scene.runtime(3)->figure.get() == promotedFigure);
    REQUIRE(scene.familiarTier(3) == 1);
    CHECK(device.texturesCreated == uploads);
    REQUIRE(scene.restoreLocal(afterPromotion));
    REQUIRE(scene.runtime(3)->figure.get() == promotedFigure);
    for (s32 frame = 0; frame < 1500 && scene.promotion().active(); ++frame) {
        scene.update(1.0 / 60.0, moving);
        REQUIRE(scene.actor(3)->position() == start);
    }
    REQUIRE_FALSE(scene.promotion().active());
    REQUIRE(scene.familiarTier(1) == 2);
    auto carried = scene.party();
    carried[0].save = CharacterSave::fromJson(carried[0].save.toJson());
    carried[1].save = CharacterSave::fromJson(carried[1].save.toJson());
    scene.close();
    REQUIRE(scene.open(device, context, world, carried, options));
    REQUIRE_FALSE(scene.promotion().active());
    REQUIRE(scene.familiarTier(3) == 1);
    REQUIRE(scene.familiarTier(1) == 2);
    scene.close();
}

TEST_CASE("a character strafes with its facing held, rings itself with a potion, and is floored",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 400;
    save.progress().inventory.potions = {1};
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{15.8f, 0.2f, 0.7f};
    options.yaw = 0.5f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    for (s32 i = 0; i < 400 && scene.animator(0)->action() != PlayerAnimator::Action::Ready; ++i) {
        scene.update(1.0 / 60.0, still); // its entrance plays out
    }
    // Strafing: it moves, in a strafing step, and faces where it did.
    const f32 facing = scene.actor(0)->yaw();
    const Vec3 from = scene.actor(0)->position();
    PlayScene::Inputs sidestep{};
    sidestep[0].strafe = true;
    sidestep[0].move.direction = Vec2{1.0f, 0.0f};
    sidestep[0].move.magnitude = 1.0f;
    bool stepped = false;
    for (s32 i = 0; i < 45; ++i) {
        scene.update(1.0 / 60.0, sidestep);
        stepped = stepped || scene.animator(0)->strafing();
    }
    REQUIRE(stepped);
    REQUIRE(scene.actor(0)->yaw() == facing);
    REQUIRE(glm::distance(scene.actor(0)->position(), from) > 1.0f);
    // With the attack held as well, weapons fly as it goes.
    sidestep[0].attack = true;
    usize flying = 0;
    for (s32 i = 0; i < 90; ++i) {
        scene.update(1.0 / 60.0, sidestep);
        flying = std::max(flying, scene.missiles().count());
    }
    REQUIRE(flying >= 2);
    REQUIRE(scene.actor(0)->yaw() == facing);
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }

    // The shield potion: the potion goes and its ring goes about with the character.
    PlayScene::Inputs ring{};
    ring[0].shieldPotion = true;
    usize rings = 0;
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, ring);
        rings = std::max(rings, scene.effects().count());
    }
    REQUIRE(scene.actor(0)->save().progress().inventory.potions.empty());
    REQUIRE(rings >= 1);
    PlayScene::Inputs walking{};
    walking[0].move.direction = Vec2{0.0f, 1.0f};
    walking[0].move.magnitude = 1.0f;
    for (s32 i = 0; i < 30; ++i) {
        scene.update(1.0 / 60.0, walking);
    }
    REQUIRE(scene.effects().count() >= 1);
    REQUIRE(glm::distance(scene.effects().effect(0).position, scene.actor(0)->position()) < 0.5f);
    for (s32 i = 0; i < 300; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.effects().count() == 0); // spent

    // A blast from in front of it throws it onto its back; it gets up again.
    const Vec3 at = scene.actor(0)->position();
    const Vec3 ahead = scene.actor(0)->facing();
    scene.blast(at + ahead * 3.0f, 8.0f, 30.0f);
    scene.update(1.0 / 60.0, walking);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::FallBack);
    const Vec3 floored = scene.actor(0)->position();
    for (s32 i = 0; i < 20; ++i) {
        scene.update(1.0 / 60.0, walking);
    }
    // It cannot walk off: only the blast throws it, back the way from the blast.
    const Vec3 thrown = scene.actor(0)->position() - floored;
    REQUIRE(glm::dot(thrown, ahead) < 0.0f);
    REQUIRE(glm::length(thrown) < 2.0f);
    for (s32 i = 0; i < 600 && scene.animator(0)->floored(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.animator(0)->floored());
    scene.blast(scene.actor(0)->position() - ahead * 3.0f, 8.0f, 30.0f);
    scene.update(1.0 / 60.0, still);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::FallForward);
    scene.close();
}

TEST_CASE("the fields' zombies are bred from their generators, chase the party, strike it and are "
          "shot down",
          "[game][screens][scene-fixture-baseline][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 400;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    // Open ground west of a grunt generator of strength two that faces away, east.
    options.position = Vec3{100.0f, 10.2f, -72.5f};
    options.yaw = kPi / 2.0f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // The fields' generators stand for a party of one, at the level's scales, breeding the
    // fields' own kind: zombies, for the grunts the records name.
    usize authored = 0;
    usize visible = 0;
    const auto& infos = world.layout().itemInfos();
    for (const ItemInstance& instance : world.layout().itemInstances()) {
        if (instance.info < 0 || static_cast<usize>(instance.info) >= infos.size() ||
            infos[static_cast<usize>(instance.info)].type != ItemInfo::kGenerator) {
            continue;
        }
        ++authored;
        visible += shownToParty(instance.minPlayers, static_cast<s32>(party.size())) ? 1 : 0;
    }
    // Other party sizes' placements stay in the roster for later presence changes.
    REQUIRE(authored > visible);
    REQUIRE(visible > 0);
    REQUIRE(scene.generators().count() == authored);
    usize standing = 0;
    for (usize g = 0; g < scene.generators().count(); ++g) {
        standing += scene.generators().standing(static_cast<s32>(g)) ? 1 : 0;
    }
    REQUIRE(standing == visible);
    REQUIRE(scene.enemies().kindLoaded(13));
    REQUIRE_FALSE(scene.enemies().kindLoaded(kGruntKind));
    s32 nearest = -1;
    for (usize g = 0; g < scene.generators().count(); ++g) {
        const auto id = static_cast<s32>(g);
        if (glm::distance(scene.generators().positionOf(id), Vec3{111.25f, 10.13f, -72.5f}) <
            1.0f) {
            nearest = id;
        }
    }
    REQUIRE(nearest >= 0);
    REQUIRE(scene.generators().tierOf(nearest) == 2);
    REQUIRE(scene.generators().mostOf(nearest) == 3); // five, at the level's three quarters
    REQUIRE(scene.generators().healthOf(nearest) == Approx(15.0f));
    // G1's LEVL initialization limit is thirteen, but camera_mode_level replaces
    // it with CAMS' gameplay capacity before any of these scene ticks breed enemies.
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.level()->maxEnemies == 25);
    // Grunts are bred for the party near them, come round to it and strike it.
    const s32 health = scene.actor(0)->save().health();
    usize most = 0;
    s32 bitten = -1;
    for (s32 i = 0; i < 900; ++i) {
        scene.update(1.0 / 60.0, still);
        most = std::max(most, scene.enemies().count());
        REQUIRE(scene.generators().livingOf(nearest) <= scene.generators().mostOf(nearest));
        if (bitten < 0 && scene.actor(0)->save().health() < health) {
            bitten = i;
            // The blow puts the white damage skin on for the next frames, and a figure
            // drawn now wears it (AAAWHITE of POWERUPS).
            REQUIRE(scene.runtime(0) != nullptr);
            CHECK(scene.runtime(0)->hitFlashTicks > 0);
            ItemArchive weapons;
            REQUIRE(weapons.load(root / "WEAPONS"));
            PartyFigures figures;
            figures.loadSkins(device, world.powerups(), weapons);
            REQUIRE(figures.hitFlash() != nullptr);
            const PortalDeparture departure;
            const PartyFigures::Scene figureScene{
                .world = world, .weapons = weapons, .departure = departure};
            device.draws.clear();
            figures.draw(device, std::span<const PlayerRuntime>(scene.runtime(0), 1), figureScene,
                         Mat4{1.0f}, CameraFrame{});
            REQUIRE_FALSE(device.draws.empty());
            CHECK(std::ranges::any_of(device.draws, [&](const auto& draw) {
                return draw.state.maskedTexture == figures.hitFlash();
            }));
        }
    }
    REQUIRE(scene.generators().bredOf(nearest) >= 1);
    REQUIRE(most >= 3);
    REQUIRE(most <= static_cast<usize>(world.level()->maxEnemies));
    REQUIRE(bitten > 0);
    REQUIRE(scene.actor(0)->save().health() < health);
    // Weapons thrown into them hurt and kill them, worth experience to the thrower; what
    // one takes it takes from what it deals.
    PlayScene::Inputs throwing{};
    throwing[0].attack = true;
    const s32 experience = scene.actor(0)->save().experience();
    usize fewest = most;
    for (s32 i = 0; i < 900; ++i) {
        scene.update(1.0 / 60.0, throwing);
        fewest = std::min(fewest, scene.enemies().count());
    }
    REQUIRE(scene.actor(0)->save().experience() > experience);
    REQUIRE(fewest < most);
    // A generator is struck through its brood: shot enough it crumbles, then is gone.
    const usize before = scene.effects().count();
    scene.generators().strike(nearest, 40.0f, 0);
    REQUIRE(scene.generators().stateOf(nearest) < 3);
    for (s32 i = 0; i < 3000 && scene.generators().standing(nearest); ++i) {
        scene.update(1.0 / 60.0, throwing);
    }
    REQUIRE_FALSE(scene.generators().standing(nearest));
    (void)before;
    scene.close();
}

/** A5ELEVATOR, the lift that lowers the Chimera's arena in LEVELA5, and how far it goes down. */
constexpr usize kA5Elevator = 25;
constexpr f32 kA5ElevatorTravel = 23;

/** Timed fire armour, whose clock a boss level holds until the encounter begins. */
constexpr f32 kTimedArmor = 120;

/** What is left of the timed fire armour the first player wears. */
f32 armorLeft(const PlayScene& scene) {
    const PowerupSlot* slot =
        scene.actor(0)->save().progress().inventory.powerup(powerup::kArmor, armor::kFireArmor);
    REQUIRE(slot != nullptr);
    return slot->strength;
}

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
    CHECK(scene.bossCamera().pitch() == Approx(0.645772f).margin(0.001f));
    CHECK(scene.bossCamera().distance() == Approx(30.0f));
    WorldCamera previous = scene.viewCamera();
    for (s32 frame = 0; frame < rate * 30 && awaitingEntrance(scene); ++frame) {
        previous = scene.viewCamera();
        scene.update(1.0 / rate, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    CHECK(glm::distance(previous.position, scene.viewCamera().position) < 0.5f);
    CHECK_FALSE(scene.bosses().view().awake);
    // Waiting at the bottom must not count as stepping on the pressure region.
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
        // However near the party comes on the stairs, only the lift's descent arms the boss.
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
    // Its authored STEP moves may advance it within the TYPE's twelve-unit home
    // radius after waking; the boss is not pinned to its initial z throughout combat.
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
    // The pad lowering the elevator, and the arena's zones chained to it.
    const LevelTriggers& triggers = world.triggers();
    const auto arenaTrigger = [&triggers](const LevelTrigger& trigger) {
        return trigger.target == static_cast<s32>(kA5Elevator) ||
               (trigger.next >= 0 && triggers.trigger(static_cast<usize>(trigger.next)).target ==
                                         static_cast<s32>(kA5Elevator));
    };
    // Up the stairs, then a halt three seconds long well within the boss's range, by three
    // dimensions and by retail's flat measure alike, yet in none of the arena's zones.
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
        CHECK_FALSE(scene.bossSubject().engaged);
    }
    CHECK_FALSE(scene.bosses().view().awake);
    CHECK(world.scene().worldTransform(kA5Elevator)[3].y == initialLift);
    CHECK(armorLeft(scene) == kTimedArmor);
    // On into the arena. The party's contact on update P sets the lift going as P ends, after
    // the boss's turn (retail's lift first moves on P+1, ProcessItemWobjs before do_enemies);
    // on P+1 the boss's probe finds its deck moving and it arms, as retail's does, and its
    // deadline first passes on P+62 at 30 a second, on P+122 at 60.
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
        CHECK(scene.bossSubject().engaged == armed);
        // The powerup clock runs after the boss's turn, as do_players follows do_enemies: three
        // times as fast from the update it arms.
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
    // It wakes on the deck on its way down, well clear of either end of the lift's travel,
    // standing where the lift stood as its turn came.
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
    // The bearer, and a companion who carries nothing.
    std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    PartyMember companion = party[0];
    companion.player = 1;
    party[0].save.progress().relics.addLegend(1); // the scimitar, the castle's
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
    const f32 crawl = 2.0f / static_cast<f32>(rate); // 0x80347B98 a second
    constexpr f32 kEpsilon = 1.0e-4f;
    constexpr f32 kStairs = 18;
    // Up the stairs the rite runs but the encounter has not begun: the party walks at its pace.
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
    // On into the arena. Each update's party moves before the boss, so what holds a step is
    // what the rite was as the update began.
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
            // The hold just ended: the companion was pushed aside all through it.
            facingAtRelease = scene.actor(1)->yaw();
            const Vec3 away = *scene.bosses().position() - scene.actor(1)->position();
            bossBearingAtRelease = std::atan2(away.x, away.z);
        }
        wasHeld = held;
        // Held, the companion's stick pushes it aside; otherwise both walk on.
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
    CHECK(fastestCrawl > crawl * 0.75f); // it crawled, rather than stood
    // Held from the update after its rising until its roar fell due, a second on.
    CHECK(heldUpdates == rate - 1);
    REQUIRE(facingAtRelease.has_value());
    CHECK(std::abs(std::remainder(*facingAtRelease - *bossBearingAtRelease, 2.0f * kPi)) < 0.1f);
    // Roared, the party walks at its pace again, back the way it came.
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
    // PlayerMotion asks nothing of the boss's life: it holds the party in rite state 2
    // (0x800816c4-0x80081720), bars potions in states 1 to 4 (0x80085264-0x80085280) and holds
    // the Chimera's party to its crawl in them while gBossActive is set (0x80081b00-0x80081b30),
    // which only BossActivate sets (0x8001b860). world_update ends the rite only on gBossDead
    // (0x80056d04-0x80056d14), set as the death's hold begins (CritterBossAI 0x8003a108).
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
    // The bearer, and a companion who carries three potions and no item.
    std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    PartyMember companion = party[0];
    companion.player = 1;
    companion.save.progress().inventory.addPotions(1, 3);
    party[0].save.progress().relics.addLegend(1); // the scimitar, the castle's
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
    const f32 crawl = 2.0f / static_cast<f32>(rate); // 0x80347B98 a second
    constexpr f32 kEpsilon = 1.0e-4f;
    // On into the arena until the Chimera has risen and holds the party; then it is slain.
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
    scene.bosses().hurt(slay);
    REQUIRE(scene.bosses().fighter().dying());
    // Apart through the throes, each to its own side of the line to the boss: steps back toward
    // the camera would meet the foot of its window as it draws back after the dying Chimera, and
    // steps across the view do not. Each update's party moves before the boss, so what holds a
    // step is what the rite was as the update began. The companion's potion, used as the hold
    // ends, plays its gesture and goes nowhere.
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
    CHECK(crawledSteps > rate); // the gesture long over
    CHECK(gestured);
    CHECK(potions() == 3);
    // Its death played, the rite is over: on the very next update both walk at their pace, and
    // the companion's potion goes off.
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
    // fn_80088EF4 refuses the grabber whose quest_state is set in a boss level (0x80089038); the
    // partner's is not asked.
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
    // The bearer plays as player 0 but stands second in the party, after a companion playing as
    // player 1, so that a party place taken for a seat would show. Both have a full meter.
    std::vector<PartyMember> party = scenario.partyMembers();
    REQUIRE(party.size() == 1);
    PartyMember companion = party[0];
    companion.player = 1;
    companion.turbo = TurboMeter::kFull;
    PartyMember bearer = party[0];
    bearer.save.progress().relics.addLegend(1); // the scimitar, the castle's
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
    // The bearer, facing the companion with the combo button down, takes hold of nobody.
    PlayScene::Inputs input{};
    input[0].combo = true;
    input[0].aimDirection = toCompanion;
    for (s32 frame = 0; frame < kRate; ++frame) {
        scene.update(1.0 / kRate, input);
        CHECK_FALSE(scene.runtime(0)->combo.active());
        CHECK_FALSE(scene.runtime(1)->combo.active());
    }
    REQUIRE(rite.stage() == LegendRite::Stage::Carried);
    // The companion, facing the bearer, takes hold of it.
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
    // world_update's earlyenemies lifts only fn_80060114's gate: the placed enemies the
    // camera sees are created during the start camera; the swarm breeds for and fights
    // nobody, the party not being in play (its players are not yet state 1).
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
    REQUIRE(scene.bossCameraOn());
    REQUIRE(scene.startCamera().active());
    REQUIRE(scene.startCamera().mode() == StartCamera::Mode::Legacy);
    // Both boss entrance solvers look at the party before it wakes. The ordinary level
    // camera is not an intermediate destination on the way to the boss camera.
    const Vec3 attention = scene.bossCamera().attention();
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
    CHECK(after.position == scene.bossCamera().camera().position);
    // The twenty-tick camera ride finishes before the boss's independent two-second
    // wake deadline. Its remaining wait must neither restart that clock nor cut the
    // camera. The older distance-paced ride used to outlast this deadline. An ordinary boss
    // arms on its first frame, the entrance's, and first passes its deadline test 61 frames
    // on at 30 a second (CritterBossAI 0x80039bd8-0x80039bfc): it wakes on the 62nd update,
    // on the 122nd at 60 a second.
    const s32 wakes = rate == 30 ? 62 : 122;
    REQUIRE(updates < 2 * rate);
    REQUIRE_FALSE(scene.bosses().view().awake);
    WorldCamera previous = after;
    while (updates < wakes) {
        // Until then the camera frames the party alone and the armour's clock holds.
        CHECK_FALSE(scene.bosses().view().awake);
        CHECK_FALSE(scene.bossSubject().engaged);
        CHECK(armorLeft(scene) == kTimedArmor);
        scene.update(1.0 / rate, {});
        ++updates;
        REQUIRE_FALSE(scene.spawning());
        CHECK(glm::distance(previous.forward(), scene.viewCamera().forward()) < 0.05f);
        CHECK(scene.viewCamera().position == scene.bossCamera().camera().position);
        previous = scene.viewCamera();
    }
    CHECK(scene.bosses().view().awake);
    CHECK(scene.bossSubject().engaged);
    // The powerup clock runs after the boss's turn, as do_players follows do_enemies: three
    // times as fast from the update it wakes.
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
    CHECK(armorLeft(scene) == kTimedArmor); // asleep, the lich holds the clock
    const f32 step = 1.0f / static_cast<f32>(rate);
    scene.bosses().wake();
    scene.update(1.0 / rate, still);
    REQUIRE(scene.bosses().view().engaged);
    CHECK(armorLeft(scene) == Approx(kTimedArmor - 3 * step));
    EnemyHit slay;
    slay.damage = 100000.0f;
    slay.player = 0;
    scene.bosses().hurt(slay);
    REQUIRE(scene.bosses().fighter().dying());
    // PlayerProcessPowerups runs a boss level's timers three times as fast while gBossActive is
    // set and gBossDead is not (0x8007ce5c-0x8007ce80): through the death's animation, and not
    // from the update its hold begins in (0x8003a108) nor after the lich has gone.
    s32 throes = 0;
    s32 spent = 0;
    for (s32 i = 0; i < rate * 20 && scene.bosses().present(); ++i) {
        const f32 before = armorLeft(scene);
        scene.update(1.0 / rate, still);
        const bool played = scene.bosses().view().deathPlayed;
        throes += played ? 0 : 1;
        if (armorLeft(scene) != before) {
            ++spent;
            CHECK(before - armorLeft(scene) == Approx(3 * step).margin(1e-4)); // f32 near 100
        }
        CHECK((armorLeft(scene) != before) == !played);
    }
    REQUIRE_FALSE(scene.bosses().present());
    CHECK(spent == throes);
    // The lich's DEATH, 269 frames of 1/30 s, runs unfinished for its first 268 updates at 30 a
    // second and 536 at 60: 26.8 seconds of the armour go with it.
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
    // A second of a speed powerup that adds half a unit a second to the pace.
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
    // PlayerProcessPowerups takes a slot's flags into the frame its time reaches nought in and
    // sets the slot aside only after (0x8007ce94-0x8007d070): the party moves at the powerup's
    // pace through that update, and without it from the next.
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
    // The approach marker nearest the start in XZ is (0.5, 31, 65), pitched 25 degrees.
    CHECK(scene.bossCamera().pitch() == Approx(0.4363321f).margin(0.001f));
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
    // Walk away from the burial, toward the blade behind the authored start.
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
    // Reverse direction: the boss wakes only on approaching the burial.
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

TEST_CASE("in the town's crypt the lich rises for the party, its meter over the screen, and "
          "the book of protection brought to it is thrown and takes its quarter",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG5/WORLDS.PS2");
    test::assetOrSkip("MONSTERS/LICH/ANIM.PS2");
    test::assetOrSkip("CRITTER/LICH.WAD");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto crypt = levels.byName("G5");
    REQUIRE(crypt.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *crypt));
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.level()->bossType == 41);
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().relics.addLegend(7); // the book of protection, the town's
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    // Open ground thirty off the boss mark, within the lich's threshold of thirty-nine.
    options.position = Vec3{0.0f, 0.2f, 30.0f};
    options.yaw = kPi;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.bosses().present());
    REQUIRE(scene.bossView().has_value());
    REQUIRE(scene.bossView()->name == "LICH");
    REQUIRE(scene.bosses().legend().stage() == LegendRite::Stage::Carried);
    REQUIRE(scene.bossMeter().bound());
    const f32 approachPitch = scene.bossCamera().pitch();
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // The boss stands at its mark; the meter shows it whole; the fight's own camera looks
    // from behind the party toward the boss. The approach pitch eases into the fight,
    // rather than snapping to the combat record's shallow angle on the wake frame: the
    // camera holds its place while its look pans to the boss, and turns no faster than
    // its speed allows.
    REQUIRE(glm::distance(*scene.bosses().position(), Vec3{0.0f, 0.0f, -0.5f}) < 2.0f);
    REQUIRE(world.level()->bossCamera.has_value());
    REQUIRE(scene.bossCameraOn());
    REQUIRE(scene.viewCamera().position.z > scene.actor(0)->position().z);
    REQUIRE(std::abs(scene.viewCamera().pitch - approachPitch) < 0.05f);
    // It wakes for the party within its threshold, its look panning to it, and backs off
    // under its speed until the boss and the party both fit, the pitch easing all the while.
    for (s32 i = 0;
         i < 900 && (!scene.bosses().view().awake || scene.bossCamera().margin() < 0.0f ||
                     scene.viewCamera().pitch >= approachPitch);
         ++i) {
        const f32 before = scene.viewCamera().pitch;
        scene.update(1.0 / 60.0, still);
        REQUIRE(std::abs(scene.viewCamera().pitch - before) < 0.1f);
    }
    REQUIRE(scene.bosses().view().awake);
    REQUIRE(scene.viewCamera().pitch < approachPitch);
    REQUIRE(scene.bossCamera().margin() >= 0.0f);
    REQUIRE(scene.bossMeter().showing());
    REQUIRE(scene.bossMeter().count() == 1);
    REQUIRE(scene.bossMeter().meter(0).shown() == scene.bossView()->maxHealth);
    REQUIRE(scene.bossMeter().meter(0).fillWidths()[0] == BossMeter::kPieceWidth);
    // It wakes for the party; the book is spent as it is held up, and thrown it takes a
    // quarter of the lich, which the meter follows down.
    const f32 whole = scene.bossView()->maxHealth;
    s32 waited = 0;
    bool entrance = false; // rising, it plays its entrance's effect from its own archive
    bool held = false;     // the book glows over the bearer's head while it is held up
    const auto find = [&scene](std::string_view tree) -> const EffectTrees::Effect* {
        for (usize e = 0; e < scene.effects().count(); ++e) {
            if (scene.effects().effect(e).name == tree) {
                return &scene.effects().effect(e);
            }
        }
        return nullptr;
    };
    const auto showing = [&find](std::string_view tree) { return find(tree) != nullptr; };
    while (!scene.bosses().legend().thrown() && waited < 3000) {
        scene.update(1.0 / 60.0, still);
        entrance = entrance || showing("GENFX");
        if (const EffectTrees::Effect* book = find(LegendShow::kHeldTree); book != nullptr) {
            held = true;
            REQUIRE(book->position.y ==
                    Approx(scene.actor(0)->position().y + LegendShow::kHeldLift).margin(0.5f));
        }
        ++waited;
    }
    REQUIRE(scene.bosses().view().awake);
    REQUIRE(scene.bosses().legend().thrown());
    REQUIRE(scene.viewCamera().pitch <= world.level()->bossCamera->maxPitch + 0.01f);
    REQUIRE(entrance);
    REQUIRE(held);
    // The level has gone dark for the rite, as for a great move, but the lich stands in
    // the level's own light: its figure is drawn brighter than the dimmed light would.
    REQUIRE(scene.bosses().legend().darkens());
    REQUIRE(scene.dimmer().offset() <= LegendRite::kDarkening + 0.1f);
    // The bearer shines through the rite (player.c 2508).
    REQUIRE(scene.runtime(scene.bosses().legend().player())->glow.level() == BodyGlow::kBearer);
    {
        const auto brightness = [](const std::vector<test::RecordedDraw>& draws,
                                   const std::set<const Texture*>& of) {
            f32 sum = 0.0f;
            usize count = 0;
            for (const test::RecordedDraw& draw : draws) {
                if (!of.contains(draw.texture)) {
                    continue;
                }
                for (const ImmediateVertex& v : draw.vertices) {
                    sum += static_cast<f32>(v.color.r + v.color.g + v.color.b);
                    ++count;
                }
            }
            return count > 0 ? sum / static_cast<f32>(count) : -1.0f;
        };
        test::FakeRenderDevice dimmed;
        scene.bosses().draw(dimmed, Mat4{1.0f}, world.lighting());
        std::set<const Texture*> bossTextures;
        for (const test::RecordedDraw& draw : dimmed.draws) {
            bossTextures.insert(draw.texture);
        }
        REQUIRE_FALSE(bossTextures.empty());
        device.draws.clear();
        scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
        REQUIRE(brightness(device.draws, bossTextures) >
                brightness(dimmed.draws, bossTextures) * 1.5f);
    }
    REQUIRE_FALSE(scene.actor(0)->save().progress().relics.hasLegend(7));
    REQUIRE(scene.bossView()->health == Approx(whole - (0.25f * whole - 1.0f)));
    const f32 struck = scene.bossView()->health;
    scene.update(1.0 / 60.0, still);
    REQUIRE(scene.bossMeter().meter(0).shown() > struck); // three a tick, not at once
    // The bearer makes the gesture of a potion used, at whose release the book leaves the
    // hand and is set burning on the lich.
    bool gestured = false;
    bool landed = false;
    for (s32 i = 0; i < 600 && !landed; ++i) {
        scene.update(1.0 / 60.0, still);
        const PlayerAnimator* body = scene.animator(0);
        REQUIRE(body != nullptr);
        gestured = gestured || body->action() == PlayerAnimator::Action::UsePotion;
        landed = showing(LegendShow::kProjectileTree);
    }
    REQUIRE(gestured);
    REQUIRE(landed);
    REQUIRE_FALSE(showing(LegendShow::kHeldTree));
    REQUIRE(glm::distance(find(LegendShow::kProjectileTree)->position, *scene.bosses().position()) <
            1.0f);
    REQUIRE(scene.actor(0)->save().progress().inventory.potions.empty()); // none spent
    // Burnt through, the book gives way to its fire for the lich's five seconds.
    for (s32 i = 0; i < 60 && !showing(LegendShow::kBurstTree); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(showing(LegendShow::kBurstTree));
    for (s32 i = 0; i < 600 && scene.bossMeter().meter(0).shown() > struck; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.bossMeter().meter(0).shown() <= scene.bossView()->health);
    REQUIRE(scene.bossMeter().meter(0).fillWidths()[1] < BossMeter::kPieceWidth - 53);
    // Roared, the lich fights on in the light again.
    for (s32 i = 0; i < 600 && scene.bosses().legend().darkens(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.bosses().legend().darkens());
    for (s32 i = 0; i < 600 && scene.dimmer().offset() < -0.05f; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.dimmer().offset() >= -0.05f);
    // Slain, the lich leaves the town's shard to everyone and its key by where it first stood,
    // however far it has chased the party: its spawn root over the mark plus LICH's key offset
    // of (-4, 4, 0), as BossDeath leaves it. The wizard comes five seconds on, names it beaten,
    // counts the realm's runestones (none found), and sees the party off to the tower.
    EnemyHit slay;
    slay.damage = 100000.0f;
    slay.player = 0;
    const WorldLocator* mark = world.layout().findLocator(LocatorKind::Boss);
    REQUIRE(mark != nullptr);
    REQUIRE(scene.bosses().spawnRoot().has_value());
    const Vec3 bossRoot = *scene.bosses().spawnRoot();
    CHECK(bossRoot.x == mark->position.x);
    CHECK(bossRoot.z == mark->position.z);
    const Vec3 shardSpot = bossRoot + Vec3{-4, 4, 0};
    CHECK(scene.bosses().keySpot() == shardSpot);
    scene.bosses().hurt(slay);
    scene.update(1.0 / 60.0, still);
    REQUIRE_FALSE(scene.bossView()->alive);
    REQUIRE_FALSE(scene.victory().running()); // Death animation owns the coin spew first.
    REQUIRE_FALSE(scene.bossMeter().showing());
    // At its death's 95th frame the lich throws the town's coins for the party (four
    // bronze and a silver for one) all round it, up steeply, which sail out and come down.
    REQUIRE_FALSE(world.goldLeft());
    const usize itemsBefore = world.placedItems().size();
    for (s32 i = 0; i < 400 && !world.goldLeft(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(world.goldLeft());
    REQUIRE(world.placedItems().size() == itemsBefore + 5);
    usize bronze = 0;
    usize aloft = 0;
    for (usize i = itemsBefore; i < world.placedItems().size(); ++i) {
        const PlacedItems::Item& coin = world.placedItems().item(i);
        bronze += coin.name == "COIN_BRONZE" ? 1 : 0;
        aloft += coin.thrown ? 1 : 0;
        REQUIRE_FALSE(coin.takeable());
    }
    REQUIRE(bronze == 4);
    REQUIRE(aloft == 5);
    for (s32 i = 0; i < 1200 && !scene.victory().running(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.victory().running());
    REQUIRE(scene.victory().stage() == BossVictory::Stage::Waiting);
    REQUIRE(LevelRef::orderOf(7) == 1);
    REQUIRE(scene.actor(0)->save().progress().relics.hasShard(1));
    bool key = false;
    for (usize e = 0; e < scene.effects().count(); ++e) {
        key = key || scene.effects().effect(e).name == "BOSSKEY";
        if (scene.effects().effect(e).name == "BOSSKEY") {
            REQUIRE(scene.effects().effect(e).position == shardSpot);
        }
    }
    REQUIRE(key);
    for (s32 i = 0; i < 400 && scene.victory().stage() != BossVictory::Stage::Defeat; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.victory().stage() == BossVictory::Stage::Defeat);
    REQUIRE(scene.victory().caption()->message == "LICH_SPEECH");
    {
        // The wizard adds onto the frame without writing depth, like the tower's: the
        // level's translucent scenery must be down before any of him.
        const auto wizard = world.items().trees.find("WIZARD");
        REQUIRE(wizard.has_value());
        std::vector<const Texture*> his;
        for (const TreeNodeInfo& node : world.items().trees.tree(*wizard).nodes) {
            if (const auto model = world.items().models.find(node.object)) {
                for (const auto& part : world.items().models.mesh(*model).parts) {
                    his.push_back(&world.items().textures.texture(device, part.texture));
                }
            }
        }
        REQUIRE_FALSE(his.empty());
        test::FakeRenderDevice deferred;
        world.scene().drawDeferred(deferred, Mat4{1}, CameraFrame::of(scene.viewCamera()));
        std::vector<const Texture*> scenery;
        for (const auto& draw : deferred.draws) {
            if (draw.blend() != BlendMode::Additive &&
                std::ranges::find(his, draw.texture) == his.end()) {
                scenery.push_back(draw.texture);
            }
        }
        device.draws.clear();
        scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
        std::optional<usize> firstWizard;
        std::optional<usize> lastScenery;
        for (usize i = 0; i < device.draws.size(); ++i) {
            const Texture* texture = device.draws[i].texture;
            if (!firstWizard.has_value() && std::ranges::find(his, texture) != his.end()) {
                firstWizard = i;
            }
            if (std::ranges::find(scenery, texture) != scenery.end()) {
                lastScenery = i;
            }
        }
        REQUIRE(firstWizard.has_value());
        if (lastScenery.has_value()) {
            REQUIRE(*lastScenery < *firstWizard);
        }
    }
    REQUIRE(scene.bossCameraOn()); // the camera stays the fight's, on the wizard
    // Movement follows the camera the player actually sees after the focus changes.
    const Vec3 beforeStep = scene.actor(0)->position();
    const f32 yaw = scene.bossCamera().yaw();
    PlayScene::Inputs walk{};
    walk[0].move = MoveInput{Vec2{1, 0}, 1};
    scene.update(1.0 / 60.0, walk);
    const Vec3 stepped = scene.actor(0)->position() - beforeStep;
    REQUIRE(glm::dot(stepped, Vec3{std::cos(yaw), 0, -std::sin(yaw)}) > 0);
    // The coins come down within a few seconds and can be taken (those that flew off the
    // level's edge are lost); left lying, they keep the wizard waiting ten seconds after
    // his lines.
    const auto stillFlying = [&world, itemsBefore] {
        for (usize i = itemsBefore; i < world.placedItems().size(); ++i) {
            if (world.placedItems().item(i).thrown) {
                return true;
            }
        }
        return false;
    };
    s32 leaving = 0;
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 i = 0; i < 600 && stillFlying() && outcome == PlayOutcome::Running; ++i) {
        outcome = scene.update(1.0 / 60.0, still);
        leaving += scene.victory().stage() == BossVictory::Stage::Leaving ? 1 : 0;
    }
    REQUIRE_FALSE(stillFlying());
    usize down = 0;
    for (usize i = itemsBefore; i < world.placedItems().size(); ++i) {
        const PlacedItems::Item& coin = world.placedItems().item(i);
        REQUIRE(coin.takeable() == coin.visible);
        down += coin.visible ? 1 : 0;
    }
    REQUIRE(down >= 1);
    REQUIRE(world.goldLeft());
    for (s32 i = 0; i < 6000 && outcome == PlayOutcome::Running; ++i) {
        outcome = scene.update(1.0 / 60.0, still);
        leaving += scene.victory().stage() == BossVictory::Stage::Leaving ? 1 : 0;
    }
    REQUIRE(leaving > BossVictory::kExitLongTicks - BossVictory::kExitSparkleTicks - 2);
    REQUIRE(scene.victory().runeQuality() == 0);
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(scene.destination().isTower());
    scene.close();
    REQUIRE_FALSE(scene.bossMeter().bound());
}

TEST_CASE("the Plague Fiend scene lends its boss frames to the arena rocks and advances them",
          "[game][screens][plague][safe-rocks][native-assets][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELK5/WORLDS.PS2");
    test::assetOrSkip("ITEMS/LEVELK5/ANIM.PS2");
    test::assetOrSkip("MONSTERS/PBOSS/ANIM.PS2");
    test::assetOrSkip("CRITTER/PBOSS.WAD");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto arena = levels.byName("K5");
    REQUIRE(arena.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *arena));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "TEST";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{0, 0, 44};
    options.yaw = kPi;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.safeRocks().size() == 3);
    ItemArchive* boss = scene.bosses().archive();
    REQUIRE(boss != nullptr);
    const auto first = boss->textures.find("BLOB_BOSS00");
    REQUIRE(first.has_value());
    std::set<const Texture*> frames;
    for (u32 i = 0; i < 15; ++i) {
        frames.insert(&boss->textures.texture(device, *first + i));
    }
    const PlayScene::Inputs still{};
    for (s32 tick = 0; tick < 1000 && awaitingEntrance(scene); ++tick) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    std::set<const Texture*> shown;
    for (s32 tick = 0; tick < 180; ++tick) {
        device.draws.clear();
        scene.safeRocks().draw(device, Mat4{1}, {});
        for (const auto& draw : device.draws) {
            if (frames.contains(draw.texture)) {
                shown.insert(draw.texture);
            }
        }
        scene.update(1.0 / 60.0, still);
    }
    CHECK(shown == frames);
    scene.close();
    device.draws.clear();
    scene.safeRocks().draw(device, Mat4{1}, {});
    CHECK(device.draws.empty());
}

TEST_CASE("the Plague javelin is carried before rising and flies at retail speed on release",
          "[game][screens][plague-flight][legend-held][native-assets][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELK5/WORLDS.PS2");
    test::assetOrSkip("ITEMS/LEVELK5/ANIM.PS2");
    test::assetOrSkip("MONSTERS/PBOSS/ANIM.PS2");
    test::assetOrSkip("CRITTER/PBOSS.WAD");
    GameConfig config;
    config.timing.tickRate = GENERATE(30U, 60U, 120U);
    const f32 step = 1.0f / static_cast<f32>(config.timing.tickRate);
    CAPTURE(config.timing.tickRate);
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto arena = levels.byName("K5");
    REQUIRE(arena);
    LevelWorld world;
    REQUIRE(world.load(device, root, *arena));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    const Scenario scenario = Scenario::load(test::dataDirectory().parent_path() /
                                             "tests/scenarios/level-k5-plague-javelin.json");
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, scenario.partyMembers(), scenario.tower));
    const auto findEffect = [&](std::string_view name) -> const EffectTrees::Effect* {
        for (usize i = 0; i < scene.effects().count(); ++i) {
            if (scene.effects().effect(i).name == name) {
                return &scene.effects().effect(i);
            }
        }
        return nullptr;
    };
    REQUIRE(scene.bosses().legend().stage() == LegendRite::Stage::Carried);
    REQUIRE(findEffect("LEGENDHLD"));
    const u32 carried = findEffect("LEGENDHLD")->id;
    CHECK(findEffect("COMBO_SPH") == nullptr);
    const auto* runtime = scene.runtime(scene.bosses().legend().player());
    REQUIRE(runtime);
    REQUIRE(runtime->figure);
    const auto hand = runtime->figure->handAttachment(PlayerFigure::bodyPlacement(
        runtime->actor.transform(), runtime->actor.save(),
        PowerupEffects::of(runtime->actor.save().progress().inventory)));
    REQUIRE(hand);
    CHECK(findEffect("LEGENDHLD")->transform() == *hand);
    CHECK(runtime->actor.save().progress().relics.hasLegend(11));
    const PlayScene::Inputs still{};
    std::optional<Vec3> previous;
    f32 flightSeconds = 0;
    f32 pathLength = 0;
    bool landed = false;
    for (u32 tick = 0; tick < 45 * config.timing.tickRate && !landed; ++tick) {
        scene.update(step, still);
        if (const auto* held = findEffect("LEGENDHLD")) {
            CHECK(held->id == carried); // charging must not recreate the held tree
            const auto pose =
                BossSequence::bearer(runtime->actor.player(), 38, std::span{runtime, 1});
            REQUIRE(pose);
            REQUIRE(pose->holdTransform);
            CHECK(held->transform() == *pose->holdTransform);
        }
        const auto* projectile = findEffect("LEGENDPRJ");
        if (projectile != nullptr) {
            CHECK(findEffect("LEGENDHLD") == nullptr);
            if (previous) {
                pathLength += glm::distance(projectile->position, *previous);
                flightSeconds += step;
            }
            previous = projectile->position;
        } else if (previous) {
            landed = scene.bosses().blinded();
            REQUIRE(landed);
        }
    }
    REQUIRE(landed);
    REQUIRE(flightSeconds > 0);
    CHECK(pathLength / flightSeconds == Catch::Approx(20).margin(0.001));
    CHECK(findEffect("LEGENDHLD") == nullptr);
}

TEST_CASE("in the mountain's lair the ice axe is held in the hand, thrown with the strong "
          "throw, flies at the dragon and freezes it, and its death spews silver",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELB6/WORLDS.PS2");
    test::assetOrSkip("ITEMS/LEVELB6/ANIM.PS2");
    test::assetOrSkip("MONSTERS/DRAGON/ANIM.PS2");
    test::assetOrSkip("CRITTER/DRAGON.WAD");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto lair = levels.byName("B6");
    REQUIRE(lair.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *lair));
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.level()->bossType == 34);
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().relics.addLegend(2); // the ice axe, the mountain's
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    // Open ground before the dragon's mark at (-3, 30, -18).
    options.position = Vec3{-5.0f, 30.0f, 8.0f};
    options.yaw = kPi;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.bosses().present());
    REQUIRE(scene.bossView()->name == "DRAGON");
    REQUIRE(scene.safeRocks().size() == 6);
    REQUIRE(scene.safeRocks().obstacles().size() == 6);
    REQUIRE(scene.bosses().height() == Approx(4.5f)); // root 18.5, body origin -14
    REQUIRE(scene.bosses().legend().stage() == LegendRite::Stage::Carried);
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const auto find = [&scene](std::string_view tree) -> const EffectTrees::Effect* {
        for (usize e = 0; e < scene.effects().count(); ++e) {
            if (scene.effects().effect(e).name == tree) {
                return &scene.effects().effect(e);
            }
        }
        return nullptr;
    };
    // The axe glows in the bearer's hand, by the body rather than high over the head.
    bool held = false;
    bool charged = false;
    s32 waited = 0;
    while (!scene.bosses().legend().thrown() && waited < 3000) {
        scene.update(1.0 / 60.0, still);
        charged =
            charged || (find(LegendShow::kAuraTree) != nullptr &&
                        find(LegendShow::chargeTree(scene.actor(0)->save().color)) != nullptr);
        if (const EffectTrees::Effect* axe = find(LegendShow::kHeldTree); axe != nullptr) {
            held = true;
            REQUIRE(axe->unlit);
            const f32 over = axe->position.y - scene.actor(0)->position().y;
            REQUIRE(over < LegendShow::kHeldLift - 1.0f);
            REQUIRE(glm::distance(axe->position, scene.actor(0)->position()) < 8.0f);
        }
        ++waited;
    }
    REQUIRE(scene.bosses().legend().thrown());
    REQUIRE(held);
    REQUIRE(charged);
    REQUIRE(scene.bosses().legend().darkens());
    const f32 whole = scene.bossView()->maxHealth;
    REQUIRE(scene.bossView()->health == Approx(whole));
    REQUIRE_FALSE(scene.bosses().frozen());
    // The strong throw's gesture lets it fly toward the dragon without the weapon going,
    // and it lands within its flight's time.
    bool gestured = false;
    bool flying = false;
    bool trailVisible = false;
    f32 nearest = 1000.0f;
    for (s32 i = 0; i < 900 && (!flying || find(LegendShow::kProjectileTree) != nullptr); ++i) {
        scene.update(1.0 / 60.0, still);
        gestured = gestured || scene.animator(0)->action() == PlayerAnimator::Action::StrongThrow;
        if (const EffectTrees::Effect* axe = find(LegendShow::kProjectileTree); axe != nullptr) {
            flying = true;
            REQUIRE(axe->unlit);
            REQUIRE(axe->trails.size() == 1);
            trailVisible = trailVisible || axe->trails.particleCount() > 0;
            REQUIRE(glm::length(axe->velocity) == Approx(LegendShow::kSpeed));
            nearest = std::min(nearest, glm::distance(axe->position, *scene.bosses().position()));
        }
    }
    REQUIRE(gestured);
    REQUIRE(flying);
    REQUIRE(trailVisible);
    REQUIRE(find(LegendShow::kProjectileTree) == nullptr);
    REQUIRE(nearest < 12.0f);
    REQUIRE(scene.missiles().count() == 0);
    REQUIRE_FALSE(find(LegendShow::kHeldTree));
    REQUIRE(scene.bossView()->health == Approx(whole - (0.1f * whole - 1.0f)));
    REQUIRE(scene.bosses().frozen());
    REQUIRE_FALSE(scene.bosses().legend().darkens());
    const auto iceSlot = world.items().textures.find("SEETHROUGH");
    REQUIRE(iceSlot.has_value());
    const Texture& ice = world.items().textures.texture(device, *iceSlot);
    device.draws.clear();
    scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
    REQUIRE(std::ranges::any_of(
        device.draws, [&ice](const auto& draw) { return draw.state.maskedTexture == &ice; }));
    device.draws.clear();
    scene.bosses().draw(device, Mat4{1.0f}, world.lighting(), &ice);
    REQUIRE_FALSE(device.draws.empty());
    for (const auto& draw : device.draws) {
        REQUIRE(draw.texture != &ice);
        REQUIRE(draw.state.maskedTexture == &ice);
        if (draw.state.alphaTest == 0.0f) {
            REQUIRE(draw.state.blend == BlendMode::Opaque);
        }
    }
    const f32 afterImpact = scene.bossView()->health;
    scene.bosses().landLegend();
    REQUIRE(scene.bossView()->health == afterImpact); // duplicate presentation callback is harmless
    // Lighting recovers while the freeze is still active, not after its twenty seconds.
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.bosses().frozen());
    REQUIRE_FALSE(scene.bosses().legend().darkens());
    REQUIRE(world.ambientOffset() == Approx(0.0f).margin(0.001f));
    // Thawed, the dragon fights on; slain, it throws the mountain's five silver coins.
    for (s32 i = 0; i < 1500 && scene.bosses().frozen(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.bosses().frozen());
    EnemyHit slay;
    slay.damage = 100000.0f;
    slay.player = 0;
    scene.bosses().hurt(slay);
    const usize itemsBefore = world.placedItems().size();
    for (s32 i = 0; i < 600 && !world.goldLeft(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(world.goldLeft());
    REQUIRE(world.placedItems().size() == itemsBefore + 5);
    for (usize i = itemsBefore; i < world.placedItems().size(); ++i) {
        REQUIRE(world.placedItems().item(i).name == "COIN_SILVER");
        REQUIRE(world.placedItems().item(i).value == 1000);
    }
    // The death animation owns the spew; the victory begins once the body is gone.
    for (s32 i = 0; i < 1200 && !scene.victory().running(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.victory().running());
    scene.close();
}

TEST_CASE("in the mountain's lair the party stands turned to the dragon from its rising until "
          "the ice axe lands, and no potion goes off until then",
          "[game][screens][legend][rite-hold][potion][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELB6/WORLDS.PS2");
    test::assetOrSkip("ITEMS/LEVELB6/ANIM.PS2");
    test::assetOrSkip("MONSTERS/DRAGON/ANIM.PS2");
    test::assetOrSkip("CRITTER/DRAGON.WAD");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto lair = levels.byName("B6");
    REQUIRE(lair.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *lair));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().relics.addLegend(2); // the ice axe, the mountain's
    save.progress().inventory.addPotions(1, 3);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    // Open floor 12.6 from the dragon's mark at (-3, 30, -18), between the safe rocks, near
    // enough for the axe to land inside the three seconds; facing away from the dragon.
    options.position = Vec3{1.0f, 30.0f, -6.0f};
    options.yaw = 0.0f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const LegendRite& rite = scene.bosses().legend();
    REQUIRE(rite.stage() == LegendRite::Stage::Carried);
    const auto potions = [&scene] {
        return scene.actor(0)->save().progress().inventory.potions.size();
    };
    // A potion used while the item is carried in plays its gesture and goes nowhere.
    PlayScene::Inputs potion{};
    potion[0].usePotion = true;
    scene.update(1.0 / 60.0, potion);
    bool gestured = false;
    for (s32 i = 0; i < 120 && rite.stage() == LegendRite::Stage::Carried; ++i) {
        scene.update(1.0 / 60.0, still);
        gestured = gestured || scene.animator(0)->conjuring();
    }
    CHECK(gestured);
    CHECK(potions() == 3);
    for (s32 i = 0; i < 3000 && rite.stage() == LegendRite::Stage::Carried; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(rite.stage() == LegendRite::Stage::Woken);
    // Risen, it holds the party, the stick pushing it aside in vain, until the axe lands
    // (ProcessEffects' impact puts the rite in state 4), well before its three seconds are up.
    PlayScene::Inputs aside{};
    aside[0].move = {{1, 0}, 1};
    s32 heldTicks = 0;
    std::optional<s32> landed;
    while (rite.holdsParty() && heldTicks < LegendRite::kLongRoarWait) {
        CAPTURE(heldTicks);
        const Vec3 from = scene.actor(0)->position();
        scene.update(1.0 / 60.0, aside);
        ++heldTicks;
        CHECK(std::abs(scene.actor(0)->position().x - from.x) <= 1.0e-4f);
        CHECK(std::abs(scene.actor(0)->position().z - from.z) <= 1.0e-4f);
        if (!landed && scene.bosses().frozen()) {
            landed = heldTicks;
        }
    }
    CAPTURE(heldTicks);
    REQUIRE(landed.has_value());
    CHECK(heldTicks == *landed); // the hold ends with the landing's update
    CHECK(heldTicks < LegendRite::kLongRoarWait - 1);
    CHECK_FALSE(rite.restrainsParty());
    const Vec3 away = *scene.bosses().position() - scene.actor(0)->position();
    CHECK(std::abs(std::remainder(scene.actor(0)->yaw() - std::atan2(away.x, away.z), 2.0f * kPi)) <
          0.1f);
    // Free again, the stick moves it and a potion goes off.
    const Vec3 before = scene.actor(0)->position();
    for (s32 i = 0; i < 10; ++i) {
        scene.update(1.0 / 60.0, aside);
    }
    CHECK(glm::distance(scene.actor(0)->position(), before) > 0.1f);
    scene.update(1.0 / 60.0, potion);
    for (s32 i = 0; i < 120 && potions() == 3; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    CHECK(potions() == 2);
    scene.close();
}

TEST_CASE("native low-health narration advances identically with absent and stopped audio",
          "[game][screens][speech-timing][determinism][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    GameConfig config;
    config.timing.tickRate = 60;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    struct SceneState {
        LevelWorld world;
        GameServices context; ///< what the scene reads while it stands
        PlayScene scene;
    };
    std::array<std::unique_ptr<SceneState>, 2> fixtures;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 2000;
    const std::array party{PartyMember{3, save}};
    for (usize profile = 0; profile < fixtures.size(); ++profile) {
        fixtures[profile] = std::make_unique<SceneState>();
        auto& fixture = *fixtures[profile];
        REQUIRE(fixture.world.load(device, root, *levels.byName("G1")));
        auto& context = fixture.context;
        context.config = &config;
        context.sounds = profile == 0 ? &sounds : nullptr;
        context.levels = &levels;
        context.unpackedRoot = root;
        PlayOptions options;
        options.welcome = false;
        options.position = Vec3{10.7f, 10.2f, -60.5f};
        REQUIRE(fixture.scene.open(device, context, fixture.world, party, options));
    }
    for (s32 tick = 0; tick < 520; ++tick) {
        for (auto& fixture : fixtures) {
            REQUIRE(fixture->scene.update(1.0 / 60, {}) == PlayOutcome::Running);
        }
    }
    for (auto& fixture : fixtures) {
        auto& scene = fixture->scene;
        REQUIRE_FALSE(awaitingEntrance(scene));
        REQUIRE(scene.soundscape().narrationTiming().empty());
        REQUIRE(scene.actor(3));
        const s32 health = scene.actor(3)->save().health();
        REQUIRE(health > 150);
        scene.hurtPlayer(3, static_cast<f32>(health - 140), HurtKind::Burn);
        REQUIRE(scene.actor(3)->save().health() <= 150);
        REQUIRE(scene.actor(3)->save().health() > 50);
        REQUIRE(scene.soundscape().narrationTiming().size() == 2);
        REQUIRE(scene.soundscape().narrationBacklog() > 0);
    }
    const auto compare = [&] {
        const auto& first = fixtures[0]->scene.soundscape();
        const auto& second = fixtures[1]->scene.soundscape();
        CHECK(std::ranges::equal(first.narrationTiming(), second.narrationTiming()));
        CHECK(std::ranges::equal(first.barkTiming(), second.barkTiming()));
        CHECK(first.narrationRoom(1) == second.narrationRoom(1));
    };
    compare();
    sounds.stopAll();
    for (s32 tick = 0; tick < 60; ++tick) {
        for (auto& fixture : fixtures) {
            REQUIRE(fixture->scene.update(1.0 / 60, {}) == PlayOutcome::Running);
        }
        compare();
    }
    for (auto& fixture : fixtures) {
        fixture->scene.close();
    }
}

TEST_CASE("a character hurt cries out by the original's rules: at once for a burn or a heavy "
          "blow, once lesser blows add up, and is named as its health runs low",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::assetOrSkip("audio/WAR.vbk");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    save.progress().health = 900;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{10.7f, 10.2f, -60.5f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still); // the level's own sounds settle
    }
    std::vector<f32> stereo(static_cast<usize>(2 * 4800), 0.0f);
    const auto live = [&] {
        mixer.mix(stereo); // stopped voices drain and are let go of
        sounds.update();
        return sounds.voiceCount();
    };
    const auto finishSpeech = [&] {
        sounds.stopAll();
        // These are isolated damage-driver cases with no intervening scene ticks.
        // Device completion no longer consumes the simulation's voice backlog.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): this fixture owns the scene.
        const_cast<LevelSoundscape&>(scene.soundscape()).updateNarration(100);
    };
    finishSpeech();
    // A light blow is felt (the hit sounds) but not cried over; enough of them are: once
    // thirty of harm has been taken, counted before the health is rounded (pain_accum), so
    // what the level and the armour leave of each blow decides which one it is.
    const s32 whole = scene.actor(0)->save().health();
    scene.hurtPlayer(0, 5.0f, HurtKind::Blow);
    REQUIRE(live() == 1);
    finishSpeech();
    REQUIRE(live() == 0);
    const s32 perBlow = whole - scene.actor(0)->save().health();
    REQUIRE(perBlow > 0);
    s32 cries = 0;
    s32 blows = 1;
    while (cries == 0 && blows < 20) {
        scene.hurtPlayer(0, 5.0f, HurtKind::Blow);
        ++blows;
        cries = static_cast<s32>(live()); // the hit's own sound waits its half second
    }
    REQUIRE(cries == 1);
    const s32 lost = whole - scene.actor(0)->save().health();
    CHECK(lost >= 30 - perBlow);
    CHECK(lost <= 30 + 2 * perBlow);
    finishSpeech();
    // A heavy blow, or a burn, is cried over at once.
    scene.hurtPlayer(0, 61.0f, HurtKind::Blow);
    REQUIRE(live() == 1);
    finishSpeech();
    // (A burn the armour takes whole is not felt at all.)
    scene.hurtPlayer(0, 1.5f, HurtKind::Burn);
    REQUIRE(live() == 0);
    scene.hurtPlayer(0, 5.0f, HurtKind::Burn);
    REQUIRE(live() == 1);
    finishSpeech();
    // Down past a hundred and fifty the narrator names the character instead.
    const s32 health = scene.actor(0)->save().health();
    REQUIRE(health > 150);
    scene.hurtPlayer(0, static_cast<f32>(health - 140), HurtKind::Burn);
    REQUIRE(scene.actor(0)->save().health() <= 150); // less what the armour takes
    REQUIRE(scene.actor(0)->save().health() > 50);
    REQUIRE(live() >= 1); // the name, the line queued after it
    finishSpeech();
    scene.hurtPlayer(0, 100.0f, HurtKind::Burn);
    REQUIRE(scene.actor(0)->save().health() <= 50);
    REQUIRE(scene.actor(0)->save().health() > 0);
    REQUIRE(live() >= 1);
    scene.close();
}

TEST_CASE("potions burst about the character or where they land, and powerups show",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelWorld world;
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    Inventory& carried = save.progress().inventory;
    carried.potions = {1, 4};
    carried.addPowerup(powerup::kWeapon, damage::kThreeWayShot, 0.0f, 30.0f);
    carried.addPowerup(powerup::kSpeed, 0, 3.0f, 30.0f);
    carried.addPowerup(powerup::kSpecial, powerup::kGrowth, 0.0f, 30.0f);
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const Inventory& now = scene.actor(0)->save().progress().inventory;
    // Worn, the speed powerup quickens the character and growth enlarges them.
    scene.update(1.0 / 60.0, still);
    CharacterSave plain;
    plain.name = "CD";
    PlayerActor bare;
    bare.spawn(0, plain, nullptr, Vec3{0.0f}, 0.0f);
    REQUIRE(PlayerFigure::bodyScale(scene.actor(0)->save(), PowerupEffects::of(now)) ==
            PowerupEffects::kGrowthScale);
    REQUIRE(PlayerFigure::bodyScale(plain, PowerupEffects{}) == 1.0f);

    // The green potion, taken last, is used first: its acid bursts about the character.
    PlayScene::Inputs use{};
    use[0].usePotion = true;
    for (s32 i = 0; i < 60 && scene.effects().count() == 0; ++i) {
        scene.update(1.0 / 60.0, use);
    }
    REQUIRE(scene.effects().count() == 1);
    REQUIRE(scene.effects().effect(0).name == "MP_ACID");
    // A warrior's little magic makes it a small one.
    REQUIRE(scene.effects().effect(0).scale > 0.25f);
    REQUIRE(scene.effects().effect(0).scale < 0.5f);
    REQUIRE(now.potions == std::vector<s32>{1});
    // Held on, no second potion goes; released and thrown, the red one flies and bursts.
    for (s32 i = 0; i < 200; ++i) {
        scene.update(1.0 / 60.0, use);
    }
    REQUIRE(now.potions.size() == 1);
    REQUIRE(scene.effects().count() == 0);
    PlayScene::Inputs toss{};
    toss[0].throwPotion = true;
    scene.update(1.0 / 60.0, still);
    for (s32 i = 0; i < 60 && scene.missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, toss);
    }
    REQUIRE(scene.missiles().count() == 1);
    REQUIRE(scene.missiles().missile(0).potion == 1);
    REQUIRE(now.potions.empty());
    for (s32 i = 0; i < 240 && scene.effects().count() == 0; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.missiles().count() == 0);
    REQUIRE(scene.effects().count() == 1);
    REQUIRE(scene.effects().effect(0).name == "MP_FIRE");
    // With no potion left the buttons do nothing.
    for (s32 i = 0; i < 30; ++i) {
        scene.update(1.0 / 60.0, use);
    }
    REQUIRE_FALSE(scene.animator(0)->conjuring());

    // The three way shot throws three axes at once; taken off in the selector, one.
    PlayScene::Inputs attack{};
    attack[0].attack = true;
    for (s32 i = 0; i < 60 && scene.missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, attack);
    }
    REQUIRE(scene.missiles().count() == 3);
    for (s32 i = 0; i < 300; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    PlayScene::Inputs open{};
    open[0].selector.up = true;
    scene.update(1.0 / 60.0, open);
    for (s32 i = 0; i < 40 && !scene.selector(0).showing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.selector(0).showing());
    PlayScene::Inputs left{};
    left[0].selector.left = true;
    for (s32 i = 0; i < 4 && now.powerups[static_cast<usize>(scene.selector(0).selection())].kind !=
                                 powerup::kWeapon;
         ++i) {
        scene.update(1.0 / 60.0, left);
    }
    scene.update(1.0 / 60.0, open); // up again: off it comes
    REQUIRE(PowerupEffects::of(now).shots() == 1);
    for (s32 i = 0; i < 60 && scene.missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, attack);
    }
    REQUIRE(scene.missiles().count() == 1);
    scene.close();
}

TEST_CASE("Archer attack releases her arrow and both companion shots through the scene",
          "[game][screens][phoenix][companion-volley][assets]") {
    const auto root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    CharacterSave save;
    save.character = 3;
    save.color = 1;
    save.progress().experience = levelExperience(99);
    save.progress().inventory.addPowerup(powerup::kSpecial, powerup::kPhoenix, 0, 600);
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    const std::vector party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 frame = 0; frame < 400 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / 60.0, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    PlayScene::Inputs attack{};
    attack[0].attack = true;
    for (s32 frame = 0; frame < 90 && scene.missiles().count() < 3; ++frame) {
        scene.update(1.0 / 60.0, attack);
    }
    REQUIRE(scene.missiles().count() == 3);
    const auto& visuals = scene.missiles().visuals();
    REQUIRE(visuals.count() == 3);
    for (usize index = 0; index < visuals.count(); ++index) {
        const auto& effect = visuals.effect(index);
        CAPTURE(effect.name, effect.position.x, effect.position.y, effect.position.z);
        REQUIRE(effect.tree);
        device.draws.clear();
        auto model = *effect.model;
        model.setAppearance({.unlit = effect.unlit,
                             .tint = effect.tint,
                             .depthWrite = effect.depthWrite,
                             .additive = effect.additive});
        model.setFrame(effect.player.sequence(), static_cast<s32>(effect.player.frame()));
        if (const auto* bank = visuals.textureAnimator(effect.archive, effect.lenders)) {
            bank->apply(model, *effect.tree, effect.player.sequence(), effect.player.frame());
        }
        model.draw(device, Mat4{1}, effect.transform(), {}, effect.pose.matrices());
        CHECK_FALSE(device.draws.empty());
        bool visible = false;
        for (const auto& draw : device.draws) {
            CHECK(draw.texture != &device.whiteTexture());
            for (usize vertex = 0; vertex + 2 < draw.vertices.size(); vertex += 3) {
                const auto& a = draw.vertices[vertex];
                const auto& b = draw.vertices[vertex + 1];
                const auto& c = draw.vertices[vertex + 2];
                visible |=
                    a.color.a > 0 && glm::length(glm::cross(b.position - a.position,
                                                            c.position - a.position)) > 0.001f;
            }
        }
        CHECK(visible);
    }
    CHECK(visuals.effect(1).name == "FAMILIAR_SPIT");
    CHECK(visuals.effect(2).name == "PHOENIX_FBALL");
    const auto& familiar = scene.missiles().missile(1);
    const auto& phoenix = scene.missiles().missile(2);
    // Counting three objects alone missed the identical origins/trajectories: Phoenix
    // concealed the earned familiar's projectile. Their simultaneous shots stay apart.
    CHECK(familiar.age == phoenix.age);
    CHECK(glm::distance(familiar.position, phoenix.position) > 2.5f);
    CHECK_FALSE(familiar.breaksPotions);
    CHECK_FALSE(phoenix.breaksPotions);
    CHECK(familiar.damage == Approx(9.9f));
    CHECK(phoenix.damage == 10);
    scene.close();
}

TEST_CASE("holding the attack throws the character's weapon again and again",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    GameServices context;
    context.config = &config;
    context.sounds = &sounds;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.spawning());
    REQUIRE(scene.missiles().count() == 0);
    REQUIRE(scene.weaponHeld(0));
    const Vec3 stood = scene.actor(0)->position();
    // Attacking with the stick pushed: the body throws where it stands, and the axe leaves
    // from beside it along its facing.
    PlayScene::Inputs attack{};
    attack[0].attack = true;
    attack[0].move = MoveInput{Vec2{0.0f, 1.0f}, 1.0f};
    const usize voices = sounds.voiceCount();
    s32 thrown = 0;
    for (s32 i = 0; i < 40 && scene.missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, attack);
        ++thrown;
    }
    REQUIRE(scene.missiles().count() == 1);
    REQUIRE(thrown > 5);
    REQUIRE(scene.animator(0)->recovering());
    REQUIRE(sounds.voiceCount() == voices + 1); // the warrior's throw
    REQUIRE(glm::distance(scene.actor(0)->position(), stood) < 0.5f);
    const PlayerMissiles::Missile& axe = scene.missiles().missile(0);
    REQUIRE(axe.owner == 0);
    REQUIRE(axe.model != nullptr);
    REQUIRE(axe.model->bound());
    const Vec3 facing = scene.actor(0)->facing();
    REQUIRE(glm::dot(glm::normalize(Vec3{axe.velocity.x, 0.0f, axe.velocity.z}), facing) > 0.999f);
    REQUIRE(glm::distance(axe.position, scene.actor(0)->followPoint()) < 6.0f);
    // Held, another follows within a second; let go, the throws stop and the body walks on.
    for (s32 i = 0; i < 60; ++i) {
        scene.update(1.0 / 60.0, attack);
    }
    PlayScene::Inputs walk{};
    walk[0].move = attack[0].move;
    for (s32 i = 0; i < 300; ++i) {
        scene.update(1.0 / 60.0, walk);
    }
    REQUIRE(scene.missiles().count() == 0); // every one stopped by the tower or its time
    REQUIRE_FALSE(scene.animator(0)->throwing());
    REQUIRE(glm::distance(scene.actor(0)->position(), stood) > 2.0f);
    scene.close();
}

TEST_CASE("Sumner greets a player who steps up to him and hands them his scroll of hints",
          "[game][screens][assets]") {
    const s32 player = GENERATE(0, 2);
    const auto slot = static_cast<usize>(player);
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    StringTable strings;
    strings.load(test::dataDirectory() / "text", config.text.language);
    test::FakeRenderDevice device;
    LevelWorld world;
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{3.3f, 2.1f, -49.0f}; // in the spot before him
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{player, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < PlayScene::kSpawnTicks + 2 && scene.spawning(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // He greets them at once; the scroll comes two seconds later.
    scene.update(1.0 / 60.0, still);
    scene.update(1.0 / 60.0, still);
    REQUIRE(scene.sumner().playing(SumnerFigure::kWelcomeIndex));
    REQUIRE_FALSE(scene.hints().active());
    for (s32 i = 0; i < 100; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.hints().active());
    for (s32 i = 0; i < 40 && !scene.hints().active(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.hints().active());
    REQUIRE(scene.hints().topics().definition().title == "How Can I Help You?");
    REQUIRE(scene.hints().topics().definition().items.size() == 4);
    REQUIRE(scene.hints().topics().definition().playerLabel ==
            std::format("Player {}", player + 1));

    // The scroll holds play: the stick moves nobody.
    const Vec3 stood = scene.actor(player)->position();
    PlayScene::Inputs walk{};
    walk[slot].move = MoveInput{Vec2{1.0f, 0.0f}, 1.0f};
    scene.update(1.0 / 60.0, walk);
    REQUIRE(scene.actor(player)->position() == stood);

    // Other controller lanes cannot navigate or dismiss this player's scroll.
    PlayScene::Inputs other{};
    other[(slot + 1) % other.size()].menu.select = true;
    other[(slot + 1) % other.size()].menu.down = true;
    other[(slot + 1) % other.size()].menu.back = true;
    scene.update(1.0 / 60.0, other);
    REQUIRE_FALSE(scene.hints().reading());
    REQUIRE(scene.hints().topics().selection() == 0);
    REQUIRE(scene.hints().active());

    // The first topic answers with the first general hint; Back returns to the topics.
    PlayScene::Inputs select{};
    select[slot].menu.select = true;
    PlayScene::Inputs back{};
    back[slot].menu.back = true;
    scene.update(1.0 / 60.0, select);
    REQUIRE(scene.hints().reading());
    REQUIRE(scene.hints().page().definition().title == "A Hint for You");
    REQUIRE(scene.hints().page().definition().body.size() == 1);
    REQUIRE(scene.hints().page().definition().body[0].starts_with("Your precious food"));
    scene.update(1.0 / 60.0, back);
    REQUIRE_FALSE(scene.hints().reading());
    // The guardians' page is titled after the guardian it speaks of.
    PlayScene::Inputs down{};
    down[slot].menu.down = true;
    scene.update(1.0 / 60.0, down);
    scene.update(1.0 / 60.0, select);
    REQUIRE(scene.hints().page().definition().title == "The Lich");
    scene.update(1.0 / 60.0, back);

    // Backing out of the topics burns the scroll; Sumner waves the player off, and the same
    // visit brings no second scroll.
    scene.update(1.0 / 60.0, back);
    REQUIRE(scene.hints().burning());
    for (s32 i = 0; i < 120 && scene.hints().active(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.hints().active());
    REQUIRE(scene.sumner().playing(SumnerFigure::kGoAwayIndex));
    for (s32 i = 0; i < 200; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.hints().active());
    scene.close();
}

TEST_CASE("a figure comes from the costume tier of its level when that archive is installed",
          "[game][screens]") {
    const auto root = test::scratchDirectory("tower-costume-tiers");
    std::filesystem::create_directories(root / "PLAYERS/WAR/BLU00");
    writeFile(root / "PLAYERS/WAR/BLU00/objects.ngc", {});
    CharacterSave save;
    save.character = 0;
    save.color = 1;
    save.progress().experience = levelExperience(1);
    REQUIRE(PlayScene::costumeDirectory(root, save).filename() == "BLU00");
    save.progress().experience = levelExperience(25); // no BLU20 archive: the untiered one
    REQUIRE(PlayScene::costumeDirectory(root, save).filename() == "BLU");
    std::filesystem::create_directories(root / "PLAYERS/WAR/BLU20");
    writeFile(root / "PLAYERS/WAR/BLU20/objects.ngc", {});
    REQUIRE(PlayScene::costumeDirectory(root, save).filename() == "BLU20");
}

TEST_CASE("quitting a level gives up what it gave, keeping lessons and save slots",
          "[game][screens][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("G1");
    REQUIRE(level.has_value());
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave entering;
    entering.name = "AB";
    entering.gold = 40;
    entering.progress().health = 300;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{13.2f, 10.2f, -59.0f};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, std::vector<PartyMember>{{2, entering}}, options));
    // What the pause menu holds: gold and health gained, a lesson learned, a slot saved to.
    std::vector<PartyMember> paused = scene.party();
    paused[0].save.gold = 999;
    paused[0].save.progress().health = 50;
    paused[0].save.helpSeen = {9};
    paused[0].slot = 4;
    const std::vector<PartyMember> left = scene.abandonedParty(paused);
    REQUIRE(left.size() == 1);
    CHECK(left[0].player == 2);
    CHECK(left[0].save.gold == 40);
    CHECK(left[0].save.health() == 300);
    CHECK(left[0].save.helpSeen == std::vector<s32>{9});
    CHECK(left[0].slot == std::optional<usize>{4});
    CHECK_FALSE(left[0].fallen);
    scene.close();
}

TEST_CASE("the tower scene refuses to open without the level", "[game][screens]") {
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelWorld world;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = test::scratchDirectory("tower-scene-none");
    PlayScene scene;
    REQUIRE_FALSE(scene.open(device, context, world, {}));
    REQUIRE_FALSE(scene.isOpen());
}

TEST_CASE("the runestone ceremony sounds the stone's fall and its landing",
          "[game][screens][tower-relics][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("PLAYERS/WAR/SFXYEL/ANIM.PS2");
    test::assetOrSkip("AUDIO/WIZTOWER.VBK");
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("L1")));
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.sounds = &sounds;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.progress().experience = levelExperience(30);
    save.progress().promotedLevel = 30;
    save.progress().relics.addRune(0);
    const std::vector<PartyMember> party{PartyMember{3, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.towerRelics().active());
    const PlayScene::Inputs still{};
    std::array<f32, 1600> frame{}; // one sixtieth of stereo output, so the lines run
    for (s32 tick = 0; tick < 500 && awaitingEntrance(scene); ++tick) {
        scene.update(1.0 / 60.0, still);
        mixer.mix(frame);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    std::optional<usize> atFall;
    bool landingHeard = false; // one more one-shot starting while the stone is placed
    usize previous = 0;
    for (s32 tick = 0; tick < 60 * 90 && scene.towerRelics().active(); ++tick) {
        const auto before = scene.towerRelics().phase();
        scene.update(1.0 / 60.0, still);
        mixer.mix(frame);
        const auto after = scene.towerRelics().phase();
        const usize voices = scene.audio().voicesPlaying();
        if (before == TowerRelics::Phase::Speech && after == TowerRelics::Phase::Placement) {
            atFall = voices; // S_RUNEFALL sets out with the stone
        } else if (before == TowerRelics::Phase::Placement &&
                   after == TowerRelics::Phase::Placement && voices > previous) {
            landingHeard = true; // S_RUNEHIT as it comes down, before the hold ends
        }
        previous = voices;
    }
    REQUIRE(atFall.has_value());
    CHECK(*atFall > 0);
    CHECK(landingHeard);
}

TEST_CASE("tower ceremony ghosts draw after Dream World scenery and retain depth testing",
          "[game][screens][promotion][tower-relics][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("PLAYERS/WAR/SFXYEL/ANIM.PS2");
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("L1")));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.progress().experience = levelExperience(30);
    save.progress().crystals[8] = LevelTriggers::crystalsNeeded(8);
    bool promotion = false;
    SECTION("level promotion") {
        save.progress().promotedLevel = 29;
        promotion = true;
    }
    SECTION("collection congratulations") {
        save.progress().promotedLevel = 30;
        save.progress().relics.addShard(8);
    }
    const std::vector<PartyMember> party{PartyMember{3, save}};
    PlayOptions options;
    options.welcome = false;
    // Back from Dream World: the wizard stands among its portals, inside their horizon sheet,
    // which the level draws translucent after everything solid.
    options.arrivalWorld = 10;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.promotion().active() == promotion);
    REQUIRE(scene.towerRelics().active() == !promotion);
    const PlayScene::Inputs still{};
    for (s32 frame = 0; frame < 500 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE(scene.promotion().active() == promotion);
    REQUIRE(scene.towerRelics().active() == !promotion);
    REQUIRE(world.startPoint(8) != nullptr);
    REQUIRE(scene.actor(3) != nullptr);
    REQUIRE(glm::distance(scene.actor(3)->position(), world.startPoint(8)->position) < 5);
    // The wizard's head, by the texture its node's mesh wears.
    ItemArchive& items = world.items();
    const auto wizard = items.trees.find("WIZARD");
    REQUIRE(wizard.has_value());
    const auto& tree = items.trees.tree(*wizard);
    const auto neck = tree.findNode("BODY1_NEC");
    REQUIRE(neck.has_value());
    const auto neckModel = items.models.find(tree.nodes[*neck].object);
    REQUIRE(neckModel.has_value());
    const Texture* head =
        &items.textures.texture(device, items.models.mesh(*neckModel).parts.front().texture);
    // What the level's translucent pass paints with, taken from that pass alone.
    test::FakeRenderDevice deferred;
    world.scene().drawDeferred(deferred, Mat4{1}, CameraFrame::of(scene.viewCamera()));
    std::vector<const Texture*> scenery;
    for (const auto& draw : deferred.draws) {
        if (draw.blend() != BlendMode::Additive) {
            scenery.push_back(draw.texture);
        }
    }
    REQUIRE_FALSE(scenery.empty());
    device.draws.clear();
    scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
    std::optional<usize> firstHead;
    std::optional<usize> lastScenery;
    for (usize i = 0; i < device.draws.size(); ++i) {
        const Texture* texture = device.draws[i].texture;
        if (texture == head && !firstHead.has_value()) {
            firstHead = i;
        }
        if (std::ranges::find(scenery, texture) != scenery.end()) {
            lastScenery = i;
        }
    }
    REQUIRE(firstHead.has_value());
    REQUIRE(lastScenery.has_value());
    // He adds onto the frame without writing depth: scenery blended after him covers him.
    REQUIRE(*lastScenery < *firstHead);
    REQUIRE(device.draws[*firstHead].state.depthTest);
    REQUIRE_FALSE(device.draws[*firstHead].state.depthWrite);
    REQUIRE(device.draws[*firstHead].blend() == BlendMode::Additive);
    scene.close();
}

TEST_CASE("G4 ghosts stay on their own side of the trapped-chest fence",
          "[game][screens][g4-ghost-fence][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG4/WORLDS.PS2");
    test::assetOrSkip("MONSTERS/GHO/ANIM.PS2");
    const s32 tier = GENERATE(1, 2, 3);
    const f32 side = GENERATE(-1.0f, 1.0f);
    CAPTURE(tier, side);
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    const auto level = levels.byName("G4");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    // The fence beside CHEST (448) and CHESTEXP (460), not a synthetic alpha plane.
    const auto& barrier = world.layout().objects()[822];
    REQUIRE(barrier.name == "G4NS#16");
    REQUIRE(barrier.position == Vec3{87.578125f, 1.796875f, -54.359375f});
    const auto fenceSlot = world.textures().find("IRON_FENCE_02");
    REQUIRE(fenceSlot);
    REQUIRE(world.textures().entry(*fenceSlot).translucent());
    const Texture* fenceTexture = &world.textures().texture(device, *fenceSlot);
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{84.140625f, -0.828125f, -52.6015625f};
    PlayScene scene;
    const std::vector<PartyMember> party{{0, CharacterSave{}}};
    REQUIRE(scene.open(device, context, world, party, options));
    constexpr s32 kGhostKind = 20;
    auto& enemies = scene.enemies();
    REQUIRE(enemyKind(kGhostKind).name == std::string_view{"GHO"});
    REQUIRE(enemies.loadKind(kGhostKind));
    EnemySpawn spawn;
    spawn.kind = kGhostKind;
    spawn.tier = tier;
    spawn.placed = true;
    spawn.position = barrier.position + Vec3{side * 5, -1.8f, 0};
    const auto ghost = enemies.spawn(spawn, {});
    REQUIRE(ghost);
    // START begins mostly underground. Test the emerged body, without a target to chase.
    const Vec3 initialPosition = enemies.positionOf(*ghost);
    enemies.setView(std::nullopt);
    for (s32 tick = 0; tick < 180 && enemies.animatorOf(*ghost)->entering(); tick += 2) {
        enemies.update(2, 1.0f / 30.0f, {});
    }
    REQUIRE_FALSE(enemies.animatorOf(*ghost)->entering());
    REQUIRE(enemies.positionOf(*ghost) == initialPosition);
    ItemArchive* archive = enemies.archive(kGhostKind);
    REQUIRE(archive != nullptr);
    const auto treeIndex = archive->trees.find("GHO" + std::to_string(tier));
    REQUIRE(treeIndex);
    const auto& node = archive->trees.tree(*treeIndex).nodes.front();
    REQUIRE(node.objectFlags == 0xC01880);
    REQUIRE(node.additive());
    REQUIRE_FALSE(node.writesDepth());
    REQUIRE(node.testsDepth());
    const auto sequence = enemies.animatorOf(*ghost)->player().sequence();
    REQUIRE(sequence < node.objectFrames.size());
    const auto model = archive->models.find(node.objectFrames[sequence].object);
    REQUIRE(model);
    std::vector<const Texture*> ghostTextures;
    for (const auto& part : archive->models.mesh(*model).parts) {
        ghostTextures.push_back(&archive->textures.texture(device, part.texture));
    }
    REQUIRE_FALSE(ghostTextures.empty());
    device.draws.clear();
    scene.render(device, makeScreenProjection(640, 448), 640, 448);
    std::optional<usize> firstGhost;
    std::optional<usize> lastFence;
    for (usize i = 0; i < device.draws.size(); ++i) {
        const auto& draw = device.draws[i];
        if (draw.texture == fenceTexture) {
            lastFence = i;
            REQUIRE(draw.state.depthWrite);
            REQUIRE(draw.state.depthTest);
            REQUIRE(draw.state.alphaTest == WorldScene::kAlphaTest);
        }
        if (std::ranges::find(ghostTextures, draw.texture) != ghostTextures.end()) {
            firstGhost = firstGhost.value_or(i);
            REQUIRE(draw.blend() == BlendMode::Additive);
            REQUIRE_FALSE(draw.state.depthWrite);
            REQUIRE(draw.state.depthTest);
        }
    }
    REQUIRE(firstGhost);
    REQUIRE(lastFence);

    // Probe emitted triangles along +X, from the fence's front face. Track only the
    // ghost's additive contribution through the two actual draw states: a solid fence
    // texel must hide the farther ghost, never the nearer one; a hole admits both.
    const auto alphaAt = [](const Texture& texture, Vec2 uv) {
        const auto& image = dynamic_cast<const test::FakeTexture&>(texture);
        const auto width = static_cast<s32>(image.width());
        const auto height = static_cast<s32>(image.height());
        const f32 x = uv.x * static_cast<f32>(width) - 0.5f;
        const f32 y = uv.y * static_cast<f32>(height) - 0.5f;
        const auto ix = static_cast<s32>(std::floor(x));
        const auto iy = static_cast<s32>(std::floor(y));
        const auto texel = [&](s32 u, s32 v) {
            const auto column = static_cast<usize>((u % width + width) % width);
            const auto row = static_cast<usize>((v % height + height) % height);
            return static_cast<f32>(image.pixels[(row * image.width() + column) * 4 + 3]) / 255;
        };
        return std::lerp(std::lerp(texel(ix, iy), texel(ix + 1, iy), x - std::floor(x)),
                         std::lerp(texel(ix, iy + 1), texel(ix + 1, iy + 1), x - std::floor(x)),
                         y - std::floor(y));
    };
    bool checkedSolid = false;
    bool checkedHole = false;
    const auto& ghostDraw = device.draws[*firstGhost];
    for (usize g = 0; g + 2 < ghostDraw.vertices.size() && !(checkedSolid && checkedHole); g += 3) {
        const auto& a = ghostDraw.vertices[g];
        const auto& b = ghostDraw.vertices[g + 1];
        const auto& c = ghostDraw.vertices[g + 2];
        // A centroid can fall entirely in a chain-link hole (notably GHO2).
        // Sample the triangle's interior without moving either authored mesh.
        for (s32 sample = 0; sample < 64 && !(checkedSolid && checkedHole); ++sample) {
            const s32 column = sample % 8;
            const s32 row = sample / 8;
            const f32 weightB = (static_cast<f32>(column) + 0.5f) / 8;
            const f32 weightC = (static_cast<f32>(row) + 0.5f) / 8;
            const f32 weightA = 1 - weightB - weightC;
            if (weightA <= 0) {
                continue;
            }
            const Vec3 point = a.position * weightA + b.position * weightB + c.position * weightC;
            const Vec2 ghostUv = a.uv * weightA + b.uv * weightB + c.uv * weightC;
            const f32 ghostAlpha =
                alphaAt(*ghostDraw.texture, ghostUv) *
                (static_cast<f32>(a.color.a) * weightA + static_cast<f32>(b.color.a) * weightB +
                 static_cast<f32>(c.color.a) * weightC) /
                255;
            if (ghostAlpha <= ghostDraw.state.alphaTest) {
                continue;
            }
            for (usize f = 0; f < device.draws.size(); ++f) {
                const auto& fence = device.draws[f];
                if (fence.texture != fenceTexture) {
                    continue;
                }
                for (usize t = 0; t + 2 < fence.vertices.size(); t += 3) {
                    const auto& p = fence.vertices[t];
                    const auto& q = fence.vertices[t + 1];
                    const auto& r = fence.vertices[t + 2];
                    if (glm::distance(p.position, barrier.position) > 9) {
                        continue;
                    }
                    const Vec2 edge1{q.position.y - p.position.y, q.position.z - p.position.z};
                    const Vec2 edge2{r.position.y - p.position.y, r.position.z - p.position.z};
                    const Vec2 offset{point.y - p.position.y, point.z - p.position.z};
                    const f32 determinant = edge1.x * edge2.y - edge1.y * edge2.x;
                    if (std::abs(determinant) < 0.001f) {
                        continue;
                    }
                    const f32 u = (offset.x * edge2.y - offset.y * edge2.x) / determinant;
                    const f32 v = (edge1.x * offset.y - edge1.y * offset.x) / determinant;
                    if (u < 0 || v < 0 || u + v > 1) {
                        continue;
                    }
                    const f32 fenceX =
                        p.position.x * (1 - u - v) + q.position.x * u + r.position.x * v;
                    const Vec2 uv = p.uv * (1 - u - v) + q.uv * u + r.uv * v;
                    const f32 fenceAlpha = alphaAt(*fence.texture, uv);
                    const bool hole = fenceAlpha < fence.state.alphaTest;
                    if ((hole && checkedHole) || (!hole && (checkedSolid || fenceAlpha < 0.5f))) {
                        continue;
                    }
                    REQUIRE((point.x - fenceX) * side > 1);
                    f32 depth = 1.0e6f;
                    f32 contribution = 0;
                    for (const usize drawIndex :
                         {*firstGhost < f ? *firstGhost : f, *firstGhost < f ? f : *firstGhost}) {
                        const auto& state = device.draws[drawIndex].state;
                        const bool isGhost = drawIndex == *firstGhost;
                        const f32 fragmentX = isGhost ? point.x : fenceX;
                        const f32 alpha = isGhost ? ghostAlpha : fenceAlpha;
                        if (alpha < state.alphaTest || (state.depthTest && fragmentX > depth)) {
                            continue;
                        }
                        contribution = isGhost ? contribution + alpha : contribution * (1 - alpha);
                        if (state.depthWrite) {
                            depth = fragmentX;
                        }
                    }
                    CAPTURE(hole, point.x, fenceX, fenceAlpha, ghostAlpha);
                    CHECK(contribution == Approx(hole || side < 0 ? ghostAlpha : 0));
                    checkedHole |= hole;
                    checkedSolid |= !hole;
                }
            }
        }
    }
    REQUIRE(checkedSolid);
    REQUIRE(checkedHole);
    // Native AddSortObject (800B9CE4) defers the ghost with a -20000 key bias;
    // the fence writes depth first, and the ghost still compares against it.
    CHECK(*lastFence < *firstGhost);
}

TEST_CASE("tower portal columns draw after horizon sheets while retaining wall occlusion",
          "[game][screens][visual-parity][assets]") {
    const auto root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("L1")));
    ExitPortals probe;
    REQUIRE(probe.bind(device, world.layout(), world.itemScope(), levels, &world.collision()));
    std::optional<Vec3> position;
    for (usize i = 0; i < probe.size(); ++i) {
        if (probe.portal(i).tag == "b1") {
            position = probe.portal(i).position;
        }
    }
    REQUIRE(position.has_value());
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.progress().crystals[2] = LevelTriggers::crystalsNeeded(2);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = position;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    bool lit = false;
    for (s32 frame = 0; frame < 300 && !lit; ++frame) {
        scene.update(1.0 / 30, still);
        for (usize i = 0; i < scene.portals().size(); ++i) {
            const auto& portal = scene.portals().portal(i);
            lit = lit || (portal.tag == "b1" && portal.action == ExitPortals::kWaiting);
        }
    }
    REQUIRE(lit);
    const auto camera = CameraFrame::of(scene.viewCamera());
    device.draws.clear();
    scene.portals().draw(device, Mat4{1}, {}, &camera, TreeModel::Pass::Effects);
    std::set<const Texture*> flame;
    for (const auto& draw : device.draws) {
        flame.insert(draw.texture);
        CHECK(draw.state.depthTest);
        CHECK_FALSE(draw.state.depthWrite);
    }
    REQUIRE_FALSE(flame.empty());
    device.draws.clear();
    world.scene().drawDeferred(device, Mat4{1}, camera);
    std::set<const Texture*> background;
    for (const auto& draw : device.draws) {
        background.insert(draw.texture);
    }
    device.draws.clear();
    scene.render(device, makeScreenProjection(640, 448), 640, 448);
    std::optional<usize> firstFlame;
    std::optional<usize> lastBackground;
    for (usize i = 0; i < device.draws.size(); ++i) {
        const auto* texture = device.draws[i].texture;
        if (flame.contains(texture) && !firstFlame.has_value()) {
            firstFlame = i;
        }
        if (background.contains(texture)) {
            lastBackground = i;
        }
    }
    REQUIRE(firstFlame.has_value());
    REQUIRE(lastBackground.has_value());
    CHECK(*lastBackground < *firstFlame);
    scene.close();
}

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
    scene.gates().draw(device, Mat4{1}, {});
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
    // This is a traversal test, not the unacknowledged wing/crystal scrolls.
    // Bank the scenario's completed records with TowerCheckMessages' sentinel.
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
    // Locked doors still block. The fix must not simply disable gate collision.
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
    // Run actual gameplay input, including the opponent/body post-collision check;
    // testing PlayerActor alone missed the second check's different probe height.
    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE_FALSE(scene.scrollLook());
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
    // A lizard generator of strength one, and open ground about it to stand on.
    const Vec3 generator{43.0f, 12.6f, -16.8f};
    std::optional<Vec3> ground;
    for (s32 d = 0; d < 8 && !ground.has_value(); ++d) {
        const f32 angle = static_cast<f32>(d) * kPi / 4.0f;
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
    // The next body bred plays its whole entrance, frame by frame, before it walks off.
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
    const TreeInfo* tree = scene.enemies().appearanceTree({10, 1, 0, false});
    REQUIRE(tree != nullptr);
    const auto entrance = tree->findSequence("START");
    REQUIRE(entrance.has_value());
    // Twenty frames at thirty a second, stepped at sixty.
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
    options.welcome = false; // the party stays where the level puts it: by the gate
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.bosses().present());
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // The gate lies beyond his waking threshold; woken all the same, he makes his entrance.
    scene.bosses().wake();
    for (s32 i = 0; i < 60 * 12; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.bossView()->awake);
    // Whole, half spent, or nearly done: his data narrows what he may do as he weakens.
    const f32 left = GENERATE(1.0f, 0.5f, 0.2f);
    CAPTURE(left);
    if (left < 1.0f) {
        EnemyHit hit;
        hit.damage = scene.bossView()->maxHealth * (1.0f - left);
        scene.bosses().hurt(hit);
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
    // Head tosses, charges, cracks and hand grabs reach the gate at every strength; the data
    // leaves him only SPIT when the party stands within twenty-five of his leashed body.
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
    // The Town places two generals for one player and eight for four.
    CHECK(generals(std::nullopt) == 2);
    CHECK(generals(4) == 8);
}

} // namespace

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
    // Change the live setting after opening, as the pause menu does.
    REQUIRE(config.combat.autoAim);
    config.combat.autoAim = enabled;
    REQUIRE(scene.actor(kPlayer));
    const auto& actor = *scene.actor(kPlayer);
    const f32 facing = actor.yaw();
    // A grunt ten units off, a quarter turn to the side: inside the acquisition cone.
    const f32 aside = facing - 0.4f;
    const Vec3 goal = actor.position() + Vec3{10.0f * std::sin(aside), 0, 10.0f * std::cos(aside)};
    REQUIRE(world.collision().floorAt(goal, 0.5f, 0.5f));
    auto& enemies = scene.enemies();
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = goal;
    spawn.direction = Vec3{-1, 0, 0};
    const auto enemy = enemies.spawn(spawn, {});
    REQUIRE(enemy);
    REQUIRE(scene.missiles().count() == 0);
    for (s32 frame = 0; frame < 90 && scene.missiles().count() == 0; ++frame) {
        PlayScene::Inputs input{};
        input[kPlayer].attack = true;
        if (cursor) {
            input[kPlayer].aimDirection = Vec3{std::sin(facing), 0, std::cos(facing)};
        }
        REQUIRE(scene.update(1.0 / 60.0, input) == PlayOutcome::Running);
    }
    REQUIRE(scene.missiles().count() >= 1);
    const Vec3 velocity = scene.missiles().missile(0).velocity;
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

TEST_CASE("the console moves the party to a point, stands the camera over it and edits the record",
          "[game][screens][dev-console][assets]") {
    const std::filesystem::path root = unpackedRoot();
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, LevelRef::tower()));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    // The town's start marker: floor the party can be put down on, well away from the way in.
    REQUIRE(world.startPoint(1) != nullptr);
    const Vec3 target = world.startPoint(1)->position;
    REQUIRE(scene.actor(0) != nullptr);
    REQUIRE(glm::distance(scene.actor(0)->position(), target) > 5.0f);
    REQUIRE(scene.relocate(target));
    const Vec3 at = scene.actor(0)->position();
    CHECK(std::hypot(at.x - target.x, at.z - target.z) < 0.01f);
    CHECK(std::abs(at.y - target.y) < 2.0f);
    CHECK(glm::distance(scene.camera().attention(), at) < 15.0f);
    // The record is the console's to edit; a level set there reaches the actor's pace.
    CharacterSave* live = scene.liveSave(0);
    REQUIRE(live != nullptr);
    const f32 pace = scene.actor(0)->speed();
    live->progress().experience = levelExperience(kMaxLevel);
    scene.restat(0);
    CHECK(scene.actor(0)->speed() > pace);
    CHECK(scene.liveSave(1) == nullptr);
    scene.close();
}

TEST_CASE(
    "the console's cheats leave a character unharmed and unseen, hide the HUD and lend the view",
    "[game][screens][dev-console][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("A1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.actor(0) != nullptr);
    const s32 health = scene.actor(0)->save().health();
    PlayScene::ConsoleCheats cheats;
    cheats.god = true;
    scene.setCheats(0, cheats);
    CHECK(scene.cheats(0).god);
    CHECK_FALSE(scene.cheats(1).god);
    scene.hurtPlayer(0, 100.0f, HurtKind::Blow);
    CHECK(scene.actor(0)->save().health() == health);
    scene.setCheats(0, {});
    scene.hurtPlayer(0, 100.0f, HurtKind::Blow);
    CHECK(scene.actor(0)->save().health() < health);
    // Unseen, the swarm's view of the character is of an invisible one.
    CHECK_FALSE(scene.opponents().views(scene.participants())[0].invisible);
    cheats = {};
    cheats.noTarget = true;
    scene.setCheats(0, cheats);
    CHECK(scene.opponents().unseen(0));
    CHECK(scene.opponents().views(scene.participants())[0].invisible);
    // The view lent to a free camera is looked through until it is taken back.
    const WorldCamera lent{.position = Vec3{1.0f, 2.0f, 3.0f}, .pitch = 0.1f, .yaw = 0.2f};
    scene.setViewOverride(lent);
    CHECK(scene.viewCamera() == lent);
    scene.setViewOverride(std::nullopt);
    CHECK_FALSE(scene.viewCamera() == lent);
    // Hidden, the HUD draws nothing over the view.
    const auto projection = makeLetterboxProjection(640, 448, 640, 448);
    device.draws.clear();
    scene.render(device, projection, 640, 448);
    const usize shown = device.draws.size();
    scene.setHudHidden(true);
    CHECK(scene.hudHidden());
    device.draws.clear();
    scene.render(device, projection, 640, 448);
    CHECK(device.draws.size() < shown);
    scene.close();
}

TEST_CASE("the console stands the swarm, the great ones, generators and pickups before the party "
          "and fells it",
          "[game][screens][dev-console][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2");
    test::unpackedOrSkip("MONSTERS/GOLEM/LEVELA/objects.json");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("A1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.actor(0) != nullptr);
    const PlayerActor& actor = *scene.actor(0);
    const Vec3 spot = actor.position() + actor.facing() * 6.0f;
    // A generator of a kind the level breeds, at the tier asked for.
    const usize generators = scene.generators().count();
    const auto stood = scene.generators().spawn(device, scene.enemies(), kGruntKind, 2, spot, 0.0f);
    REQUIRE(stood.has_value());
    CHECK(scene.generators().count() == generators + 1);
    CHECK(scene.generators().kindOf(*stood) == kGruntKind);
    // One of the swarm, exactly where asked.
    REQUIRE(scene.enemies().loadKind(kGruntKind));
    const auto grunt = scene.enemies().spawn(EnemySpawn{.kind = kGruntKind,
                                                        .tier = 1,
                                                        .position = spot,
                                                        .direction = -actor.facing(),
                                                        .placed = true},
                                             scene.opponents().views(scene.participants()));
    REQUIRE(grunt.has_value());
    CHECK(scene.enemies().alive(*grunt));
    // A great one, its archive loaded for it.
    CHECK(scene.critters().spawnGolem(spot, 0.0f).has_value());
    // A pickup by one of the level's records.
    const auto& infos = world.layout().itemInfos();
    const auto pickup = std::ranges::find_if(
        infos, [](const ItemInfo& info) { return info.type == ItemInfo::kPowerup; });
    REQUIRE(pickup != infos.end());
    const usize items = world.placedItems().size();
    CHECK(world.placeItem(device, pickup->name, spot));
    CHECK(world.placedItems().size() == items + 1);
    // Felled where it stands, once.
    REQUIRE(scene.kill(0));
    CHECK(scene.fallen(0));
    CHECK_FALSE(scene.kill(0));
    scene.close();
}

TEST_CASE("in the tower the console stands visitors from other levels: the swarm, a costumed "
          "great one and another level's object, with that level's voices",
          "[game][screens][dev-console][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    test::unpackedOrSkip("MONSTERS/GOLEM/LEVELG/objects.json");
    test::unpackedOrSkip("ITEMS/LEVELE/objects.json");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, LevelRef::tower()));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.actor(0) != nullptr);
    const PlayerActor& actor = *scene.actor(0);
    const Vec3 spot = actor.position() + actor.facing() * 6.0f;
    // The town's voices lent, its grunts stand in the tower.
    const auto town = levels.byName("G1");
    REQUIRE(town.has_value());
    WorldData data;
    REQUIRE(data.load(root / town->worldDataFile()));
    const LevelInfo* townInfo = data.level("G1");
    REQUIRE(townInfo != nullptr);
    const LevelAudioInfo* townAudio = data.audio(townInfo->audioIndex);
    REQUIRE(townAudio != nullptr);
    CHECK(scene.borrowOpponentSounds(*townInfo, townAudio));
    CHECK_FALSE(scene.borrowOpponentSounds(*townInfo, nullptr)); // no record, no bank
    REQUIRE(scene.enemies().loadKind(kGruntKind));
    EnemySpawn birth;
    birth.kind = kGruntKind;
    birth.position = spot;
    birth.direction = -actor.facing();
    birth.placed = true;
    const auto grunt = scene.enemies().spawn(birth, scene.opponents().views(scene.participants()));
    REQUIRE(grunt.has_value());
    CHECK(scene.enemies().alive(*grunt));
    CHECK(scene.generators().spawn(device, scene.enemies(), kGruntKind, 1, spot, 0.0f).has_value());
    // The temple's mixed brood, its bodies out of the temple's item archive, breeding its four
    // kinds at the temple's strength however tough it was asked to be.
    const auto temple = levels.byName("E1");
    REQUIRE(temple.has_value());
    ItemArchive* templeItems = scene.borrowItems(*temple);
    REQUIRE(templeItems != nullptr);
    CHECK(scene.borrowItems(*temple) == templeItems); // kept, not loaded again
    const auto brood = scene.generators().spawn(device, scene.enemies(), Generators::kTempleBrood,
                                                3, spot, 0.0f, templeItems);
    REQUIRE(brood.has_value());
    CHECK(scene.generators().kindOf(*brood) == Generators::kTempleBrood);
    // A golem in the town's costume, which the tower has none of its own.
    CHECK(scene.critters().spawnGolem(spot, 0.0f, 'G').has_value());
    // One of the town's objects, out of its archive.
    WorldLayout townLayout;
    REQUIRE(townLayout.load(root / town->directory));
    ModelSet townModels;
    REQUIRE(townModels.load(root / town->directory));
    const auto object = std::ranges::find_if(townLayout.objects(), [&](const WorldObject& item) {
        return !item.particles() && townModels.find(item.name).has_value();
    });
    REQUIRE(object != townLayout.objects().end());
    CHECK(scene.spawnObject(*town, object->name, spot, 0.0f));
    CHECK(scene.spawnedObjectCount() == 1);
    CHECK_FALSE(scene.spawnObject(*town, "NOTHING_OF_THE_KIND", spot, 0.0f));
    scene.close();
    CHECK(scene.spawnedObjectCount() == 0);
}

TEST_CASE("the console picks what stands under the cursor, marks it out while selected and "
          "flies a character through everything",
          "[game][screens][dev-console][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("A1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.actor(0) != nullptr);
    // Nothing rendered yet: nothing to pick under.
    CHECK_FALSE(scene.pick(Vec2{0.5f, 0.5f}).has_value());
    const auto projection = makeLetterboxProjection(640, 448, 640, 448);
    scene.render(device, projection, 640, 448);
    // The character's chest, projected to the view, picks the character.
    const PlayerActor& actor = *scene.actor(0);
    const Mat4 clip =
        scene.viewCamera().clipTransform(config.horizontalFovRadians(), 640, 448, projection);
    const Vec4 projected =
        clip * Vec4{actor.position() + Vec3{0.0f, actor.height() * 0.5f, 0.0f}, 1};
    REQUIRE(projected.w > 0.0f);
    const Vec2 cursor = (Vec2{projected} / projected.w + Vec2{1.0f}) * 0.5f;
    const auto picked = scene.pick(cursor);
    REQUIRE(picked.has_value());
    CHECK(picked->kind == SceneSelection::Kind::Player);
    CHECK(picked->id == 0);
    CHECK(picked->name == "AB");
    CHECK(picked->token() == "player#0");
    // Off the view, nothing.
    CHECK_FALSE(scene.pick(Vec2{2.0f, 2.0f}).has_value());
    // Selected, it is marked out as the scene draws: the rim's orange is among the draws,
    // and gone once the selection is let go.
    const auto orange = [&] {
        return std::ranges::any_of(device.draws, [](const auto& draw) {
            return !draw.vertices.empty() && draw.vertices[0].color == SelectionHighlight::kRim;
        });
    };
    scene.select(picked);
    CHECK(scene.selection() == picked);
    device.draws.clear();
    scene.render(device, projection, 640, 448);
    CHECK(orange());
    scene.select(std::nullopt);
    device.draws.clear();
    scene.render(device, projection, 640, 448);
    CHECK_FALSE(orange());
    // Noclip lifts the character where no floor is and turns it, and the step leaves it
    // there, its input the console's.
    const Vec3 before = actor.position();
    REQUIRE(scene.noclipMove(0, Vec3{0.0f, 8.0f, 0.0f}, 1.0f));
    CHECK(actor.position().y == Approx(before.y + 8.0f));
    CHECK(actor.yaw() == Approx(1.0f));
    PlayScene::ConsoleCheats cheats;
    cheats.noclip = true;
    scene.setCheats(0, cheats);
    CHECK(scene.cheats(0).noclip);
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    CHECK(actor.position().y == Approx(before.y + 8.0f).margin(0.01f)); // held aloft
    // Set down again, it falls to its floor.
    scene.setCheats(0, {});
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    CHECK(actor.position().y < before.y + 7.0f);
    CHECK_FALSE(scene.noclipMove(3, Vec3{0.0f, 1.0f, 0.0f}, std::nullopt)); // nobody is player four
    scene.close();
    CHECK_FALSE(scene.selection().has_value());
}

TEST_CASE("a timed powerup drains and a potion is spent while the console's cheats are off",
          "[game][screens][dev-console][assets]") {
    const std::filesystem::path root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2");
    const GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *levels.byName("A1")));
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    CharacterSave save;
    save.name = "AB";
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    CharacterSave* live = scene.liveSave(0);
    REQUIRE(live != nullptr);
    Inventory& inventory = live->progress().inventory;
    inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0.0f, 30.0f);
    REQUIRE(inventory.addPotions(1, 2) == 2);
    const PowerupSlot* held = inventory.powerup(powerup::kArmor, armor::kInvulnerable);
    REQUIRE(held != nullptr);
    CHECK(held->strength == Approx(30.0f));
    // A second of play takes a second off the powerup, cheats or none.
    PlayScene::ConsoleCheats cheats;
    cheats.noTarget = true;
    scene.setCheats(0, cheats);
    for (s32 i = 0; i < 60; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    held = inventory.powerup(powerup::kArmor, armor::kInvulnerable);
    REQUIRE(held != nullptr);
    CHECK(held->strength == Approx(29.0f).margin(0.1f));
    // A potion used is a potion gone.
    PlayScene::Inputs drinking{};
    drinking[0].usePotion = true;
    for (s32 i = 0; i < 3; ++i) {
        scene.update(1.0 / 60.0, drinking);
    }
    for (s32 i = 0; i < 60; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    CHECK(inventory.potions.size() == 1);
    scene.close();
}
