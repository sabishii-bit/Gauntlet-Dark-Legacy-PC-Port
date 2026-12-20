#include <algorithm>
#include <cmath>
#include <optional>
#include <span>

#include "engine/assets/ModelSet.h"
#include "engine/assets/WorldData.h"
#include "engine/math/Math.h"
#include "engine/world/SelectionHighlight.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "PlaySceneFixture.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/Generators.h"
#include "game/level/SpawnedObjects.h"
#include "game/scenes/SceneSelection.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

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

    REQUIRE(world.startPoint(1) != nullptr);
    const Vec3 target = world.startPoint(1)->position;
    REQUIRE(scene.actor(0) != nullptr);
    REQUIRE(glm::distance(scene.actor(0)->position(), target) > 5.0f);
    REQUIRE(scene.relocate(target));
    const Vec3 at = scene.actor(0)->position();
    CHECK(std::hypot(at.x - target.x, at.z - target.z) < 0.01f);
    CHECK(std::abs(at.y - target.y) < 2.0f);
    CHECK(glm::distance(scene.camera().attention(), at) < 15.0f);

    const auto* live = scene.liveSave(0);
    REQUIRE(live != nullptr);
    const f32 pace = scene.actor(0)->speed();
    auto updated = *live;
    updated.progress().experience = levelExperience(kMaxLevel);
    REQUIRE(scene.replaceSave(0, updated));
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

    CHECK_FALSE(scene.opponents().views(scene.participants())[0].invisible);
    cheats = {};
    cheats.noTarget = true;
    scene.setCheats(0, cheats);
    CHECK(scene.opponents().unseen(0));
    CHECK(scene.opponents().views(scene.participants())[0].invisible);

    const WorldCamera lent{.position = Vec3{1.0f, 2.0f, 3.0f}, .pitch = 0.1f, .yaw = 0.2f};
    scene.setViewOverride(lent);
    CHECK(scene.viewCamera() == lent);
    scene.setViewOverride(std::nullopt);
    CHECK_FALSE(scene.viewCamera() == lent);

    const auto projection = makeLetterboxProjection(640, 448, 640, 448);
    device.draws.clear();
    scene.render(device, projection, 640, 448);
    const usize shown = device.draws.size();
    scene.setHudHidden(true);
    CHECK(scene.overlay().hidden());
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

    const usize generators = scene.generators().count();
    const auto stood = test::OpponentsSeam(scene).spawnGenerator(device, kGruntKind, 2, spot, 0.0f);
    REQUIRE(stood.has_value());
    CHECK(scene.generators().count() == generators + 1);
    CHECK(scene.generators().kindOf(*stood) == kGruntKind);

    REQUIRE(test::OpponentsSeam(scene).loadKind(kGruntKind));
    const auto grunt =
        test::OpponentsSeam(scene).spawnEnemy(EnemySpawn{.kind = kGruntKind,
                                                         .tier = 1,
                                                         .position = spot,
                                                         .direction = -actor.facing(),
                                                         .placed = true},
                                              scene.opponents().views(scene.participants()));
    REQUIRE(grunt.has_value());
    CHECK(scene.enemies().alive(*grunt));

    CHECK(test::OpponentsSeam(scene).spawnGolem(spot, 0.0f).has_value());

    const auto& infos = world.layout().itemInfos();
    const auto pickup = std::ranges::find_if(
        infos, [](const ItemInfo& info) { return info.type == ItemInfo::kPowerup; });
    REQUIRE(pickup != infos.end());
    const usize items = world.placedItems().size();
    CHECK(world.placeItem(device, pickup->name, spot));
    CHECK(world.placedItems().size() == items + 1);

    REQUIRE(scene.kill(0));
    CHECK(scene.roster().fallen(0));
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

    const auto town = levels.byName("G1");
    REQUIRE(town.has_value());
    WorldData data;
    REQUIRE(data.load(root / town->worldDataFile()));
    const LevelInfo* townInfo = data.level("G1");
    REQUIRE(townInfo != nullptr);
    const LevelAudioInfo* townAudio = data.audio(townInfo->audioIndex);
    REQUIRE(townAudio != nullptr);
    CHECK(scene.borrowOpponentSounds(*townInfo, townAudio));
    CHECK_FALSE(scene.borrowOpponentSounds(*townInfo, nullptr));
    REQUIRE(test::OpponentsSeam(scene).loadKind(kGruntKind));
    EnemySpawn birth;
    birth.kind = kGruntKind;
    birth.position = spot;
    birth.direction = -actor.facing();
    birth.placed = true;
    const auto grunt =
        test::OpponentsSeam(scene).spawnEnemy(birth, scene.opponents().views(scene.participants()));
    REQUIRE(grunt.has_value());
    CHECK(scene.enemies().alive(*grunt));
    CHECK(test::OpponentsSeam(scene).spawnGenerator(device, kGruntKind, 1, spot, 0.0f).has_value());

    const auto temple = levels.byName("E1");
    REQUIRE(temple.has_value());
    const ItemArchive* templeItems = scene.borrowItems(*temple);
    REQUIRE(templeItems != nullptr);
    CHECK(scene.borrowItems(*temple) == templeItems);
    const auto brood = scene.spawnGenerator(Generators::kTempleBrood, 3, spot, 0.0f, *temple);
    REQUIRE(brood.has_value());
    CHECK(scene.generators().kindOf(*brood) == Generators::kTempleBrood);

    CHECK(test::OpponentsSeam(scene).spawnGolem(spot, 0.0f, 'G').has_value());

    WorldLayout townLayout;
    REQUIRE(townLayout.load(root / town->directory));
    ModelSet townModels;
    REQUIRE(townModels.load(root / town->directory));
    const auto object = std::ranges::find_if(townLayout.objects(), [&](const WorldObject& item) {
        return !item.particles() && townModels.find(item.name).has_value();
    });
    REQUIRE(object != townLayout.objects().end());
    CHECK(scene.spawnObject(*town, object->name, spot, 0.0f));
    CHECK(scene.spawnedObjects().count() == 1);
    CHECK_FALSE(scene.spawnObject(*town, "NOTHING_OF_THE_KIND", spot, 0.0f));
    scene.close();
    CHECK(scene.spawnedObjects().count() == 0);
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

    CHECK_FALSE(scene.pick(Vec2{0.5f, 0.5f}).has_value());
    const auto projection = makeLetterboxProjection(640, 448, 640, 448);
    scene.render(device, projection, 640, 448);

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

    CHECK_FALSE(scene.pick(Vec2{2.0f, 2.0f}).has_value());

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
    CHECK(actor.position().y == Approx(before.y + 8.0f).margin(0.01f));

    scene.setCheats(0, {});
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    CHECK(actor.position().y < before.y + 7.0f);
    CHECK_FALSE(scene.noclipMove(3, Vec3{0.0f, 1.0f, 0.0f}, std::nullopt));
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
    const auto* live = scene.liveSave(0);
    REQUIRE(live != nullptr);
    auto updated = *live;
    auto& starting = updated.progress().inventory;
    starting.addPowerup(powerup::kArmor, armor::kInvulnerable, 0.0f, 30.0f);
    REQUIRE(starting.addPotions(1, 2) == 2);
    REQUIRE(scene.replaceSave(0, updated));
    const auto& inventory = live->progress().inventory;
    const PowerupSlot* held = inventory.powerup(powerup::kArmor, armor::kInvulnerable);
    REQUIRE(held != nullptr);
    CHECK(held->strength == Approx(30.0f));

    PlayScene::ConsoleCheats cheats;
    cheats.noTarget = true;
    scene.setCheats(0, cheats);
    for (s32 i = 0; i < 60; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    held = inventory.powerup(powerup::kArmor, armor::kInvulnerable);
    REQUIRE(held != nullptr);
    CHECK(held->strength == Approx(29.0f).margin(0.1f));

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
