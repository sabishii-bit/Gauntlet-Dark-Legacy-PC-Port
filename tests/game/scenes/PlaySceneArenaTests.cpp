#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <span>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/ModelSet.h"
#include "engine/assets/WorldData.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "PlaySceneFixture.h"
#include "game/app/Scenario.h"
#include "game/bosses/BossSequence.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/players/PlayerControls.h"
#include "game/players/PowerupEffects.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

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
    save.progress().relics.addLegend(7);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;

    options.position = Vec3{0.0f, 0.2f, 30.0f};
    options.yaw = kScenePi;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.bosses().present());
    REQUIRE(scene.bossView().has_value());
    REQUIRE(scene.bossView()->name == "LICH");
    REQUIRE(scene.bosses().legend().stage() == LegendRite::Stage::Carried);
    REQUIRE(scene.opponents().meter().bound());
    const f32 approachPitch = scene.cameras().bossCamera().pitch();
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }

    REQUIRE(glm::distance(*scene.bosses().position(), Vec3{0.0f, 0.0f, -0.5f}) < 2.0f);
    REQUIRE(world.level()->bossCamera.has_value());
    REQUIRE(scene.cameras().bossCameraOn());
    REQUIRE(scene.viewCamera().position.z > scene.actor(0)->position().z);
    REQUIRE(std::abs(scene.viewCamera().pitch - approachPitch) < 0.05f);

    for (s32 i = 0;
         i < 900 && (!scene.bosses().view().awake || scene.cameras().bossCamera().margin() < 0.0f ||
                     scene.viewCamera().pitch >= approachPitch);
         ++i) {
        const f32 before = scene.viewCamera().pitch;
        scene.update(1.0 / 60.0, still);
        REQUIRE(std::abs(scene.viewCamera().pitch - before) < 0.1f);
    }
    REQUIRE(scene.bosses().view().awake);
    REQUIRE(scene.viewCamera().pitch < approachPitch);
    REQUIRE(scene.cameras().bossCamera().margin() >= 0.0f);
    REQUIRE(scene.opponents().meter().showing());
    REQUIRE(scene.opponents().meter().count() == 1);
    REQUIRE(scene.opponents().meter().meter(0).shown() == scene.bossView()->maxHealth);
    REQUIRE(scene.opponents().meter().meter(0).fillWidths()[0] == BossMeter::kPieceWidth);

    const f32 whole = scene.bossView()->maxHealth;
    s32 waited = 0;
    bool entrance = false;
    bool held = false;
    const auto find = [&scene](std::string_view tree) -> const EffectTrees::Effect* {
        for (usize e = 0; e < scene.combat().effects().count(); ++e) {
            if (scene.combat().effects().effect(e).name == tree) {
                return &scene.combat().effects().effect(e);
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

    REQUIRE(scene.bosses().legend().darkens());
    REQUIRE(scene.combat().dimmer().offset() <= LegendRite::kDarkening + 0.1f);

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
    REQUIRE(scene.opponents().meter().meter(0).shown() > struck);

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
    REQUIRE(scene.actor(0)->save().progress().inventory.potions.empty());

    for (s32 i = 0; i < 60 && !showing(LegendShow::kBurstTree); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(showing(LegendShow::kBurstTree));
    for (s32 i = 0; i < 600 && scene.opponents().meter().meter(0).shown() > struck; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.opponents().meter().meter(0).shown() <= scene.bossView()->health);
    REQUIRE(scene.opponents().meter().meter(0).fillWidths()[1] < BossMeter::kPieceWidth - 53);

    for (s32 i = 0; i < 600 && scene.bosses().legend().darkens(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.bosses().legend().darkens());
    for (s32 i = 0; i < 600 && scene.combat().dimmer().offset() < -0.05f; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.combat().dimmer().offset() >= -0.05f);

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
    test::OpponentsSeam(scene).hurtBoss(slay);
    scene.update(1.0 / 60.0, still);
    REQUIRE_FALSE(scene.bossView()->alive);
    REQUIRE_FALSE(scene.victory().running());
    REQUIRE_FALSE(scene.opponents().meter().showing());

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
    for (usize e = 0; e < scene.combat().effects().count(); ++e) {
        key = key || scene.combat().effects().effect(e).name == "BOSSKEY";
        if (scene.combat().effects().effect(e).name == "BOSSKEY") {
            REQUIRE(scene.combat().effects().effect(e).position == shardSpot);
        }
    }
    REQUIRE(key);
    for (s32 i = 0; i < 400 && scene.victory().stage() != BossVictory::Stage::Defeat; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.victory().stage() == BossVictory::Stage::Defeat);
    REQUIRE(scene.victory().caption()->message == "LICH_SPEECH");
    {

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
    REQUIRE(scene.cameras().bossCameraOn());

    const Vec3 beforeStep = scene.actor(0)->position();
    const f32 yaw = scene.cameras().bossCamera().yaw();
    PlayScene::Inputs walk{};
    walk[0].move = MoveInput{Vec2{1, 0}, 1};
    scene.update(1.0 / 60.0, walk);
    const Vec3 stepped = scene.actor(0)->position() - beforeStep;
    REQUIRE(glm::dot(stepped, Vec3{std::cos(yaw), 0, -std::sin(yaw)}) > 0);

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
    REQUIRE_FALSE(scene.opponents().meter().bound());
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
    options.yaw = kScenePi;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.fixtures().safeRocks().size() == 3);
    const auto* boss = test::OpponentsSeam(scene).bossArchive();
    REQUIRE(boss != nullptr);
    const auto first = boss->textures.find("BLOB_BOSS00");
    REQUIRE(first.has_value());
    std::set<const Texture*> frames;
    for (u32 i = 0; i < 15; ++i) {
        frames.insert(test::OpponentsSeam(scene).bossTexture(device, *first + i));
    }
    const PlayScene::Inputs still{};
    for (s32 tick = 0; tick < 1000 && awaitingEntrance(scene); ++tick) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    std::set<const Texture*> shown;
    for (s32 tick = 0; tick < 180; ++tick) {
        device.draws.clear();
        scene.fixtures().safeRocks().draw(device, Mat4{1}, {});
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
    scene.fixtures().safeRocks().draw(device, Mat4{1}, {});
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
        for (usize i = 0; i < scene.combat().effects().count(); ++i) {
            if (scene.combat().effects().effect(i).name == name) {
                return &scene.combat().effects().effect(i);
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
            CHECK(held->id == carried);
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
    save.progress().relics.addLegend(2);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;

    options.position = Vec3{-5.0f, 30.0f, 8.0f};
    options.yaw = kScenePi;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.bosses().present());
    REQUIRE(scene.bossView()->name == "DRAGON");
    REQUIRE(scene.fixtures().safeRocks().size() == 6);
    REQUIRE(scene.fixtures().safeRocks().obstacles().size() == 6);
    REQUIRE(scene.bosses().height() == Approx(4.5f));
    REQUIRE(scene.bosses().legend().stage() == LegendRite::Stage::Carried);
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const auto find = [&scene](std::string_view tree) -> const EffectTrees::Effect* {
        for (usize e = 0; e < scene.combat().effects().count(); ++e) {
            if (scene.combat().effects().effect(e).name == tree) {
                return &scene.combat().effects().effect(e);
            }
        }
        return nullptr;
    };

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
    REQUIRE(scene.combat().missiles().count() == 0);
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
    test::OpponentsSeam(scene).landLegend();
    REQUIRE(scene.bossView()->health == afterImpact);

    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.bosses().frozen());
    REQUIRE_FALSE(scene.bosses().legend().darkens());
    REQUIRE(world.ambientOffset() == Approx(0.0f).margin(0.001f));

    for (s32 i = 0; i < 1500 && scene.bosses().frozen(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.bosses().frozen());
    EnemyHit slay;
    slay.damage = 100000.0f;
    slay.player = 0;
    test::OpponentsSeam(scene).hurtBoss(slay);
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
    save.progress().relics.addLegend(2);
    save.progress().inventory.addPotions(1, 3);
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;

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
    CHECK(heldTicks == *landed);
    CHECK(heldTicks < LegendRite::kLongRoarWait - 1);
    CHECK_FALSE(rite.restrainsParty());
    const Vec3 away = *scene.bosses().position() - scene.actor(0)->position();
    CHECK(std::abs(std::remainder(scene.actor(0)->yaw() - std::atan2(away.x, away.z),
                                  2.0f * kScenePi)) < 0.1f);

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
        GameServices context;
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
        scene.update(1.0 / 60.0, still);
    }
    std::vector<f32> stereo(static_cast<usize>(2 * 4800), 0.0f);
    const auto live = [&] {
        mixer.mix(stereo);
        sounds.update();
        return sounds.voiceCount();
    };
    const auto finishSpeech = [&] {
        sounds.stopAll();

        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<LevelSoundscape&>(scene.soundscape()).updateNarration(100);
    };
    finishSpeech();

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
        cries = static_cast<s32>(live());
    }
    REQUIRE(cries == 1);
    const s32 lost = whole - scene.actor(0)->save().health();
    CHECK(lost >= 30 - perBlow);
    CHECK(lost <= 30 + 2 * perBlow);
    finishSpeech();

    scene.hurtPlayer(0, 61.0f, HurtKind::Blow);
    REQUIRE(live() == 1);
    finishSpeech();

    scene.hurtPlayer(0, 1.5f, HurtKind::Burn);
    REQUIRE(live() == 0);
    scene.hurtPlayer(0, 5.0f, HurtKind::Burn);
    REQUIRE(live() == 1);
    finishSpeech();

    const s32 health = scene.actor(0)->save().health();
    REQUIRE(health > 150);
    scene.hurtPlayer(0, static_cast<f32>(health - 140), HurtKind::Burn);
    REQUIRE(scene.actor(0)->save().health() <= 150);
    REQUIRE(scene.actor(0)->save().health() > 50);
    REQUIRE(live() >= 1);
    finishSpeech();
    scene.hurtPlayer(0, 100.0f, HurtKind::Burn);
    REQUIRE(scene.actor(0)->save().health() <= 50);
    REQUIRE(scene.actor(0)->save().health() > 0);
    REQUIRE(live() >= 1);
    scene.close();
}
