#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <span>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/ModelSet.h"
#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "PlaySceneFixture.h"
#include "game/characters/Party.h"
#include "game/combat/DamageTypes.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyAnimator.h"
#include "game/enemies/EnemyKinds.h"
#include "game/level/LevelTriggers.h"
#include "game/players/PlayerControls.h"
#include "game/players/PowerupEffects.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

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

    scene.update(1.0 / 60.0, still);
    CharacterSave plain;
    plain.name = "CD";
    PlayerActor bare;
    bare.spawn(0, plain, nullptr, Vec3{0.0f}, 0.0f);
    REQUIRE(PlayerFigure::bodyScale(scene.actor(0)->save(), PowerupEffects::of(now)) ==
            PowerupEffects::kGrowthScale);
    REQUIRE(PlayerFigure::bodyScale(plain, PowerupEffects{}) == 1.0f);

    PlayScene::Inputs use{};
    use[0].usePotion = true;
    for (s32 i = 0; i < 60 && scene.combat().effects().count() == 0; ++i) {
        scene.update(1.0 / 60.0, use);
    }
    REQUIRE(scene.combat().effects().count() == 1);
    REQUIRE(scene.combat().effects().effect(0).name == "MP_ACID");

    REQUIRE(scene.combat().effects().effect(0).scale > 0.25f);
    REQUIRE(scene.combat().effects().effect(0).scale < 0.5f);
    REQUIRE(now.potions == std::vector<s32>{1});

    for (s32 i = 0; i < 200; ++i) {
        scene.update(1.0 / 60.0, use);
    }
    REQUIRE(now.potions.size() == 1);
    REQUIRE(scene.combat().effects().count() == 0);
    PlayScene::Inputs toss{};
    toss[0].throwPotion = true;
    scene.update(1.0 / 60.0, still);
    for (s32 i = 0; i < 60 && scene.combat().missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, toss);
    }
    REQUIRE(scene.combat().missiles().count() == 1);
    REQUIRE(scene.combat().missiles().missile(0).potion == 1);
    REQUIRE(now.potions.empty());
    for (s32 i = 0; i < 240 && scene.combat().effects().count() == 0; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.combat().missiles().count() == 0);
    REQUIRE(scene.combat().effects().count() == 1);
    REQUIRE(scene.combat().effects().effect(0).name == "MP_FIRE");

    for (s32 i = 0; i < 30; ++i) {
        scene.update(1.0 / 60.0, use);
    }
    REQUIRE_FALSE(scene.animator(0)->conjuring());

    PlayScene::Inputs attack{};
    attack[0].attack = true;
    for (s32 i = 0; i < 60 && scene.combat().missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, attack);
    }
    REQUIRE(scene.combat().missiles().count() == 3);
    for (s32 i = 0; i < 300; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    PlayScene::Inputs open{};
    open[0].selector.up = true;
    scene.update(1.0 / 60.0, open);
    for (s32 i = 0; i < 40 && !scene.overlay().hud().selector(0).showing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.overlay().hud().selector(0).showing());
    PlayScene::Inputs left{};
    left[0].selector.left = true;
    for (s32 i = 0;
         i < 4 &&
         now.powerups[static_cast<usize>(scene.overlay().hud().selector(0).selection())].kind !=
             powerup::kWeapon;
         ++i) {
        scene.update(1.0 / 60.0, left);
    }
    scene.update(1.0 / 60.0, open);
    REQUIRE(PowerupEffects::of(now).shots() == 1);
    for (s32 i = 0; i < 60 && scene.combat().missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, attack);
    }
    REQUIRE(scene.combat().missiles().count() == 1);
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
    for (s32 frame = 0; frame < 90 && scene.combat().missiles().count() < 3; ++frame) {
        scene.update(1.0 / 60.0, attack);
    }
    REQUIRE(scene.combat().missiles().count() == 3);
    const auto& visuals = scene.combat().missiles().visuals();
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
    const auto& familiar = scene.combat().missiles().missile(1);
    const auto& phoenix = scene.combat().missiles().missile(2);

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
    REQUIRE(scene.combat().missiles().count() == 0);
    REQUIRE(scene.roster().weaponHeld(0));
    const Vec3 stood = scene.actor(0)->position();

    PlayScene::Inputs attack{};
    attack[0].attack = true;
    attack[0].move = MoveInput{Vec2{0.0f, 1.0f}, 1.0f};
    const usize voices = sounds.voiceCount();
    s32 thrown = 0;
    for (s32 i = 0; i < 40 && scene.combat().missiles().count() == 0; ++i) {
        scene.update(1.0 / 60.0, attack);
        ++thrown;
    }
    REQUIRE(scene.combat().missiles().count() == 1);
    REQUIRE(thrown > 5);
    REQUIRE(scene.animator(0)->recovering());
    REQUIRE(sounds.voiceCount() == voices + 1);
    REQUIRE(glm::distance(scene.actor(0)->position(), stood) < 0.5f);
    const PlayerMissiles::Missile& axe = scene.combat().missiles().missile(0);
    REQUIRE(axe.owner == 0);
    REQUIRE(axe.model != nullptr);
    REQUIRE(axe.model->bound());
    const Vec3 facing = scene.actor(0)->facing();
    REQUIRE(glm::dot(glm::normalize(Vec3{axe.velocity.x, 0.0f, axe.velocity.z}), facing) > 0.999f);
    REQUIRE(glm::distance(axe.position, scene.actor(0)->followPoint()) < 6.0f);

    for (s32 i = 0; i < 60; ++i) {
        scene.update(1.0 / 60.0, attack);
    }
    PlayScene::Inputs walk{};
    walk[0].move = attack[0].move;
    for (s32 i = 0; i < 300; ++i) {
        scene.update(1.0 / 60.0, walk);
    }
    REQUIRE(scene.combat().missiles().count() == 0);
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
    options.position = Vec3{3.3f, 2.1f, -49.0f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{player, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < PlayScene::kSpawnTicks + 2 && scene.spawning(); ++i) {
        scene.update(1.0 / 60.0, still);
    }

    scene.update(1.0 / 60.0, still);
    scene.update(1.0 / 60.0, still);
    REQUIRE(scene.dialogue().sumner().playing(SumnerFigure::kWelcomeIndex));
    REQUIRE_FALSE(scene.dialogue().hintMenu().active());
    for (s32 i = 0; i < 100; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.dialogue().hintMenu().active());
    for (s32 i = 0; i < 40 && !scene.dialogue().hintMenu().active(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.dialogue().hintMenu().active());
    REQUIRE(scene.dialogue().hintMenu().topics().definition().title == "How Can I Help You?");
    REQUIRE(scene.dialogue().hintMenu().topics().definition().items.size() == 4);
    REQUIRE(scene.dialogue().hintMenu().topics().definition().playerLabel ==
            std::format("Player {}", player + 1));

    const Vec3 stood = scene.actor(player)->position();
    PlayScene::Inputs walk{};
    walk[slot].move = MoveInput{Vec2{1.0f, 0.0f}, 1.0f};
    scene.update(1.0 / 60.0, walk);
    REQUIRE(scene.actor(player)->position() == stood);

    PlayScene::Inputs other{};
    other[(slot + 1) % other.size()].menu.select = true;
    other[(slot + 1) % other.size()].menu.down = true;
    other[(slot + 1) % other.size()].menu.back = true;
    scene.update(1.0 / 60.0, other);
    REQUIRE_FALSE(scene.dialogue().hintMenu().reading());
    REQUIRE(scene.dialogue().hintMenu().topics().selection() == 0);
    REQUIRE(scene.dialogue().hintMenu().active());

    PlayScene::Inputs select{};
    select[slot].menu.select = true;
    PlayScene::Inputs back{};
    back[slot].menu.back = true;
    scene.update(1.0 / 60.0, select);
    REQUIRE(scene.dialogue().hintMenu().reading());
    REQUIRE(scene.dialogue().hintMenu().page().definition().title == "A Hint for You");
    REQUIRE(scene.dialogue().hintMenu().page().definition().body.size() == 1);
    REQUIRE(
        scene.dialogue().hintMenu().page().definition().body[0].starts_with("Your precious food"));
    scene.update(1.0 / 60.0, back);
    REQUIRE_FALSE(scene.dialogue().hintMenu().reading());

    PlayScene::Inputs down{};
    down[slot].menu.down = true;
    scene.update(1.0 / 60.0, down);
    scene.update(1.0 / 60.0, select);
    REQUIRE(scene.dialogue().hintMenu().page().definition().title == "The Lich");
    scene.update(1.0 / 60.0, back);

    scene.update(1.0 / 60.0, back);
    REQUIRE(scene.dialogue().hintMenu().burning());
    for (s32 i = 0; i < 120 && scene.dialogue().hintMenu().active(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.dialogue().hintMenu().active());
    REQUIRE(scene.dialogue().sumner().playing(SumnerFigure::kGoAwayIndex));
    for (s32 i = 0; i < 200; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.dialogue().hintMenu().active());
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
    save.progress().experience = levelExperience(25);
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
    REQUIRE(scene.travel().relics().active());
    const PlayScene::Inputs still{};
    std::array<f32, 1600> frame{};
    for (s32 tick = 0; tick < 500 && awaitingEntrance(scene); ++tick) {
        scene.update(1.0 / 60.0, still);
        mixer.mix(frame);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    std::optional<usize> atFall;
    bool landingHeard = false;
    usize previous = 0;
    for (s32 tick = 0; tick < 60 * 90 && scene.travel().relics().active(); ++tick) {
        const auto before = scene.travel().relics().phase();
        scene.update(1.0 / 60.0, still);
        mixer.mix(frame);
        const auto after = scene.travel().relics().phase();
        const usize voices = scene.audio().voicesPlaying();
        if (before == TowerRelics::Phase::Speech && after == TowerRelics::Phase::Placement) {
            atFall = voices;
        } else if (before == TowerRelics::Phase::Placement &&
                   after == TowerRelics::Phase::Placement && voices > previous) {
            landingHeard = true;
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

    options.arrivalWorld = 10;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.travel().promotion().active() == promotion);
    REQUIRE(scene.travel().relics().active() == !promotion);
    const PlayScene::Inputs still{};
    for (s32 frame = 0; frame < 500 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    REQUIRE(scene.travel().promotion().active() == promotion);
    REQUIRE(scene.travel().relics().active() == !promotion);
    REQUIRE(world.startPoint(8) != nullptr);
    REQUIRE(scene.actor(3) != nullptr);
    REQUIRE(glm::distance(scene.actor(3)->position(), world.startPoint(8)->position) < 5);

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
    const auto& enemies = scene.enemies();
    REQUIRE(enemyKind(kGhostKind).name == std::string_view{"GHO"});
    REQUIRE(test::OpponentsSeam(scene).loadKind(kGhostKind));
    EnemySpawn spawn;
    spawn.kind = kGhostKind;
    spawn.tier = tier;
    spawn.placed = true;
    spawn.position = barrier.position + Vec3{side * 5, -1.8f, 0};
    const auto ghost = test::OpponentsSeam(scene).spawnEnemy(spawn, {});
    REQUIRE(ghost);

    const Vec3 initialPosition = enemies.positionOf(*ghost);
    test::OpponentsSeam(scene).finishEntrance(*ghost, 2, 1.0f / 30.0f, 180);
    REQUIRE_FALSE(enemies.animatorOf(*ghost)->entering());
    REQUIRE(enemies.positionOf(*ghost) == initialPosition);
    const ItemArchive* archive = enemies.archiveOf(kGhostKind);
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
    const auto ghostTextures =
        test::OpponentsSeam(scene).loadEnemyTextures(device, kGhostKind, *model);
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
