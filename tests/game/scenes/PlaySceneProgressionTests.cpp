#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <span>

#include "engine/assets/StringTable.h"
#include "engine/assets/WorldData.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "PlaySceneFixture.h"
#include "game/characters/Party.h"
#include "game/combat/DamageTypes.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/Generators.h"
#include "game/level/ItemFigure.h"
#include "game/players/PlayerControls.h"
#include "game/players/TurboMeter.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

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
        most = std::max(most, scene.combat().missiles().count());
        emptyHanded = emptyHanded || !scene.roster().weaponHeld(0);
    }
    REQUIRE(most >= 6);
    REQUIRE(emptyHanded);
    REQUIRE(scene.roster().weaponHeld(0));
    scene.close();
}

TEST_CASE("walking into a grunt deals automatic melee damage without firing equipped ammunition",
          "[game][screens][automatic-melee-scene][autoattack][combat-settings][assets]") {
    const bool enabled = GENERATE(true, false);
    const bool characterEnabled = GENERATE(true, false);
    const u32 weapon = GENERATE(damage::kSuperShot, damage::kHammer);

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

    save.progress().inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0, -1);
    constexpr s32 kPlayer = 3;
    const std::array party{PartyMember{kPlayer, save}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{18.8f, 0.2f, 0.7f};
    options.yaw = kScenePi * 0.5f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 frame = 0; frame < 400 && awaitingEntrance(scene); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));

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
        for (usize i = 0; i < scene.fixtures().barrels().size(); ++i) {
            if (scene.fixtures().barrels().standing(i)) {
                const auto& barrel = scene.fixtures().barrels().barrel(i);
                const Vec3 offset = barrel.figure.position() - point;
                REQUIRE(std::hypot(offset.x, offset.z) - barrel.radius > actor.reach() + 2.0f);
            }
        }
    }
    const auto& enemies = scene.enemies();
    REQUIRE(enemies.within(start, 8).empty());
    REQUIRE(scene.generators().within(start, 8).empty());
    REQUIRE(test::OpponentsSeam(scene).loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = goal;
    spawn.direction = Vec3{-1, 0, 0};
    const auto enemy = test::OpponentsSeam(scene).spawnEnemy(spawn, {});
    REQUIRE(enemy);
    const f32 health = enemies.healthOf(*enemy);
    REQUIRE(health > 0);
    REQUIRE(enemies.kindOf(*enemy) == kGruntKind);
    REQUIRE(glm::distance(start, enemies.positionOf(*enemy)) - enemies.radiusOf(*enemy) >
            actor.reach() + 1.0f);
    REQUIRE(scene.combat().missiles().count() == 0);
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
        CHECK(scene.combat().missiles().count() == 0);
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
    options.position = Vec3{18.8f, 0.2f, 0.7f};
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

    constexpr f32 kHeldSwingMargin = 2.0f;
    const f32 meleeReach = actor->reach() + kHeldSwingMargin;
    bool checkedStartBarrel = false;
    for (usize i = 0; i < scene.fixtures().barrels().size(); ++i) {
        if (!scene.fixtures().barrels().standing(i)) {
            continue;
        }
        const auto& barrel = scene.fixtures().barrels().barrel(i);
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
        for (usize m = 0; m < scene.combat().missiles().count(); ++m) {
            largest = std::max(largest, scene.combat().missiles().missile(m).scale);
            hardest = std::max(hardest, scene.combat().missiles().missile(m).damage);
        }
    }
    REQUIRE(largest == 2.0f);
    REQUIRE(hardest >= 2.0f * PlayerMissiles::kLeastDamage);
    REQUIRE(scene.roster().turboMeter(0)->held() > 0.0f);

    REQUIRE(world.level()->tuning.experience == Catch::Approx(2.85f));
    const f32 meter = scene.roster().turboMeter(0)->held();
    scene.awardExperience(0, 100);
    REQUIRE(scene.actor(0)->save().experience() == 285);
    REQUIRE(scene.roster().turboMeter(0)->held() == Catch::Approx(meter + 0.025f * 285.0f));
    const f32 fed = scene.roster().turboMeter(0)->held();
    scene.awardExperience(0, 100, false);
    REQUIRE(scene.actor(0)->save().experience() == 570);
    REQUIRE(scene.roster().turboMeter(0)->held() == Catch::Approx(fed));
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

    const s32 health = scene.actor(0)->save().health();
    const auto before = scene.roster().seatFigureDirectory(0);

    scene.awardExperience(0, levelExperience(10) - levelExperience(9) + 1, false);
    scene.update(1.0 / 60.0, still);
    const s32 gained = experienceLevel(scene.actor(0)->save().experience());
    REQUIRE(gained >= 10);
    REQUIRE(scene.actor(0)->save().health() == health + 100);
    REQUIRE(scene.overlay().hud().help().showing());
    REQUIRE(scene.overlay().hud().help().lines().front() == std::format("LEVEL {}", gained));
    if (before.has_value()) {
        const auto after = scene.roster().seatFigureDirectory(0);
        REQUIRE(after.has_value());
        REQUIRE(after == before);
        REQUIRE(scene.actor(0)->save().progress().promotionPending());
    }

    for (s32 i = 0; i < 700; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const auto tiered = scene.roster().seatFigureDirectory(0);
    scene.awardExperience(0, levelExperience(gained + 1) - levelExperience(gained) + 1, false);
    scene.update(1.0 / 60.0, still);
    const s32 next = experienceLevel(scene.actor(0)->save().experience());
    REQUIRE(next > gained);
    REQUIRE(scene.overlay().hud().help().lines().front() == std::format("LEVEL {}", next));
    if (next / 10 == gained / 10) {
        REQUIRE(scene.roster().seatFigureDirectory(0) == tiered);
    }
    scene.close();
}

TEST_CASE("after every update no one holds more than 9999 health, whatever raised it",
          "[game][screens][health-limit][assets]") {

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
    CharacterSave fresh;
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

    constexpr s32 kPlenty = 50000;
    scene.awardExperience(0, kPlenty, false);
    scene.awardExperience(1, levelExperience(10) - levelExperience(9) + 1, false);
    scene.update(step, still);
    REQUIRE(experienceLevel(scene.actor(0)->save().experience()) >= 97);
    REQUIRE(experienceLevel(scene.actor(1)->save().experience()) >= 10);
    CHECK(scene.actor(0)->save().health() == kHealthLimit);
    CHECK(scene.actor(1)->save().health() == kStartingHealth + 100);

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
    REQUIRE(scene.travel().promotion().active());
    REQUIRE(scene.roster().familiarTier(3) == 0);
    REQUIRE(scene.roster().familiarTier(1) == 1);
    PlayScene::Inputs moving{};
    moving[3].move = MoveInput{Vec2{1, 0}, 1};
    for (s32 frame = 0; frame < 500 && awaitingEntrance(scene); ++frame) {
        scene.update(1.0 / 60.0, moving);
    }
    REQUIRE_FALSE(awaitingEntrance(scene));
    const Vec3 start = scene.actor(3)->position();
    const auto costume = scene.roster().seatFigureDirectory(s32{3});
    for (s32 frame = 0; frame < 359; ++frame) {
        scene.update(1.0 / 60.0, moving);
    }
    REQUIRE(scene.roster().seatFigureDirectory(s32{3}) == costume);
    REQUIRE(scene.roster().familiarTier(3) == 0);
    PlayScene::LocalSnapshot beforePromotion;
    REQUIRE(scene.saveLocal(beforePromotion));
    const PlayerFigure* oldFigure = scene.runtime(3)->figure.get();
    scene.update(1.0 / 60.0, moving);
    REQUIRE(scene.roster().familiarTier(3) == 1);
    REQUIRE(scene.actor(3)->save().progress().appearanceLevel() == 30);
    REQUIRE_FALSE(scene.animator(3)->entering());
    const PlayerFigure* promotedFigure = scene.runtime(3)->figure.get();
    REQUIRE(promotedFigure != oldFigure);
    PlayScene::LocalSnapshot afterPromotion;
    REQUIRE(scene.saveLocal(afterPromotion));
    const auto uploads = device.texturesCreated;
    REQUIRE(scene.restoreLocal(beforePromotion));
    REQUIRE(scene.runtime(3)->figure.get() == oldFigure);
    REQUIRE(scene.roster().familiarTier(3) == 0);
    scene.update(1.0 / 60.0, moving);
    REQUIRE(scene.runtime(3)->figure.get() == promotedFigure);
    REQUIRE(scene.roster().familiarTier(3) == 1);
    CHECK(device.texturesCreated == uploads);
    REQUIRE(scene.restoreLocal(afterPromotion));
    REQUIRE(scene.runtime(3)->figure.get() == promotedFigure);
    for (s32 frame = 0; frame < 1500 && scene.travel().promotion().active(); ++frame) {
        scene.update(1.0 / 60.0, moving);
        REQUIRE(scene.actor(3)->position() == start);
    }
    REQUIRE_FALSE(scene.travel().promotion().active());
    REQUIRE(scene.roster().familiarTier(1) == 2);
    auto carried = scene.party();
    carried[0].save = CharacterSave::fromJson(carried[0].save.toJson());
    carried[1].save = CharacterSave::fromJson(carried[1].save.toJson());
    scene.close();
    REQUIRE(scene.open(device, context, world, carried, options));
    REQUIRE_FALSE(scene.travel().promotion().active());
    REQUIRE(scene.roster().familiarTier(3) == 1);
    REQUIRE(scene.roster().familiarTier(1) == 2);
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
        scene.update(1.0 / 60.0, still);
    }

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

    sidestep[0].attack = true;
    usize flying = 0;
    for (s32 i = 0; i < 90; ++i) {
        scene.update(1.0 / 60.0, sidestep);
        flying = std::max(flying, scene.combat().missiles().count());
    }
    REQUIRE(flying >= 2);
    REQUIRE(scene.actor(0)->yaw() == facing);
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }

    PlayScene::Inputs ring{};
    ring[0].shieldPotion = true;
    usize rings = 0;
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, ring);
        rings = std::max(rings, scene.combat().effects().count());
    }
    REQUIRE(scene.actor(0)->save().progress().inventory.potions.empty());
    REQUIRE(rings >= 1);
    PlayScene::Inputs walking{};
    walking[0].move.direction = Vec2{0.0f, 1.0f};
    walking[0].move.magnitude = 1.0f;
    for (s32 i = 0; i < 30; ++i) {
        scene.update(1.0 / 60.0, walking);
    }
    REQUIRE(scene.combat().effects().count() >= 1);
    REQUIRE(glm::distance(scene.combat().effects().effect(0).position, scene.actor(0)->position()) <
            0.5f);
    for (s32 i = 0; i < 300; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.combat().effects().count() == 0);

    const Vec3 at = scene.actor(0)->position();
    const Vec3 ahead = scene.actor(0)->facing();
    scene.blast(at + ahead * 3.0f, 8.0f, 30.0f);
    scene.update(1.0 / 60.0, walking);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::FallBack);
    const Vec3 floored = scene.actor(0)->position();
    for (s32 i = 0; i < 20; ++i) {
        scene.update(1.0 / 60.0, walking);
    }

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

    options.position = Vec3{100.0f, 10.2f, -72.5f};
    options.yaw = kScenePi / 2.0f;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }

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
    REQUIRE(scene.generators().mostOf(nearest) == 3);
    REQUIRE(scene.generators().healthOf(nearest) == Approx(15.0f));

    REQUIRE(world.level() != nullptr);
    REQUIRE(world.level()->maxEnemies == 25);

    const s32 health = scene.actor(0)->save().health();
    usize most = 0;
    s32 bitten = -1;
    for (s32 i = 0; i < 900; ++i) {
        scene.update(1.0 / 60.0, still);
        most = std::max(most, scene.enemies().count());
        REQUIRE(scene.generators().livingOf(nearest) <= scene.generators().mostOf(nearest));
        if (bitten < 0 && scene.actor(0)->save().health() < health) {
            bitten = i;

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

    const usize before = scene.combat().effects().count();
    test::OpponentsSeam(scene).strikeGenerator(nearest, 40.0f, 0);
    REQUIRE(scene.generators().stateOf(nearest) < 3);
    for (s32 i = 0; i < 3000 && scene.generators().standing(nearest); ++i) {
        scene.update(1.0 / 60.0, throwing);
    }
    REQUIRE_FALSE(scene.generators().standing(nearest));
    (void)before;
    scene.close();
}
