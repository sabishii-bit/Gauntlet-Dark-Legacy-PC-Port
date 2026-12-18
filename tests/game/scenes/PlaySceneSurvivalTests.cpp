#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/StringTable.h"
#include "engine/assets/WorldData.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "PlaySceneFixture.h"
#include "game/characters/ClassData.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyMissiles.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelTriggers.h"
#include "game/level/TowerAccess.h"
#include "game/players/PlayerControls.h"
#include "game/players/TurboMeter.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/widgets/ScrollBox.h"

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
        options.position = Vec3{-36.2f, 26.5f, -125.3f};
        PlayScene scene;
        const std::vector<PartyMember> party{PartyMember{0, save, 3}};
        REQUIRE(scene.open(device, context, world, party, options));
        const usize lying = world.placedItems().size();
        const PlayScene::Inputs still{};
        scene.hurtPlayer(0, 5000.0f, HurtKind::Burn);
        REQUIRE(scene.roster().fallen(0));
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

    fall(0);
    CHECK(scene.status(0).towerPrompt);
    PlayScene::Inputs wait{};
    wait[0].menu.select = true;
    scene.update(1.0 / 60.0, wait);
    CHECK_FALSE(scene.status(0).towerPrompt);
    CHECK(scene.status(0).inTower);
    CHECK(scene.party().size() == 2);

    fall(1);
    PlayScene::Inputs quit{};
    quit[1].menu.back = true;
    scene.update(1.0 / 60.0, quit);
    CHECK_FALSE(scene.status(1).active);
    REQUIRE(scene.party().size() == 1);
    CHECK(scene.party()[0].player == 0);
    scene.close();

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
    options.position = Vec3{-36.2f, 26.5f, -125.3f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    scene.setCheats(0, PlayScene::ConsoleCheats{.noTarget = true});
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 600 && scene.actor(0)->save().health() == 400; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.opponents().missiles().count() == 0);
    REQUIRE(scene.opponents().missiles().burstCount() == 0);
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

    PlayScene::Inputs walking{};
    walking[0].move.direction = Vec2{1.0f, 0.0f};
    walking[0].move.magnitude = 1.0f;
    scene.update(1.0 / 60.0, walking);
    REQUIRE(scene.animator(0) != nullptr);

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

    save.progress().crystals[1] = LevelTriggers::crystalsNeeded(1);
    PartyMember member{0, save};
    member.fallen = true;
    const std::vector<PartyMember> party{member};
    PlayOptions back;
    back.welcome = false;
    back.arriving = true;
    back.arrivalWorld = 7;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, back));
    const Vec3 ring{37.8f, -6.3f, -117.5f};
    REQUIRE(glm::distance(scene.actor(0)->position(), ring) < 3.0f);
    REQUIRE_FALSE(scene.roster().fallen(0));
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
    walking[0].menu.select = true;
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

    PlayOptions fresh;
    fresh.welcome = false;
    REQUIRE(scene.open(device, context, world, party, fresh));
    REQUIRE(scene.startCamera().active());
    CHECK(scene.viewCamera().position == world.entranceCamera()->position);
    scene.close();

    back.position = spawn;
    REQUIRE(scene.open(device, context, world, party, back));
    CHECK_FALSE(scene.startCamera().active());
    CHECK(scene.viewCamera().position == scene.camera().camera().position);
    scene.close();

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

    constexpr u32 kForestMarker = 5;
    const s32 forest = TowerAccess::kMarkerWorlds[kForestMarker];
    const s32 forestGate = TowerAccess::kWorldGates[static_cast<usize>(forest)];
    const WorldLocator* wing = world.startPoint(kForestMarker);
    REQUIRE(wing != nullptr);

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

    const PlayOptions back = scene.reentry();
    scene.close();
    REQUIRE(scene.open(device, context, world, party, back));
    CHECK(glm::distance(scene.actor(0)->position(), wing->position) < 3.0f);
    const auto camera = world.entranceCamera(wing->next);
    REQUIRE(camera);
    REQUIRE(scene.startCamera().active());
    CHECK(scene.viewCamera().position == camera->position);
    CHECK(scene.viewCamera().position != world.entranceCamera()->position);

    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 1200 && scene.spawning(); ++i) {
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.spawning());
    CHECK(scene.dialogue().welcome().intro() == PlayScene::Intro::None);
    CHECK_FALSE(scene.scroll().active());
    scene.close();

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
    options.position = Vec3{13.2f, 10.2f, -59.0f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, party, options));
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 300 && !scene.overlay().hud().help().showing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.overlay().hud().help().id() == HelpMessages::kChestNeedsKey);
    REQUIRE(scene.overlay().hud().help().lines() == std::vector<std::string>{"IL FAUT UNE CLEF"});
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
    REQUIRE(scene.roster().turboMeter(0) != nullptr);
    REQUIRE(scene.roster().turboMeter(3) == nullptr);
    const PlayScene::Inputs still{};

    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    for (s32 i = 0; i < 120; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.roster().turboMeter(0)->held() == TurboMeter::kFull);
    REQUIRE(scene.roster().turboMeter(0)->shown() == TurboMeter::kFull);
    REQUIRE(scene.roster().turboMeter(0)->flash() == TurboMeter::Flash::Glow);
    const StatusBoxView view = scene.status(0);
    REQUIRE(view.turbo.has_value());
    REQUIRE(view.turbo->front == Color::rgba(255, 0, 0));
    REQUIRE_FALSE(scene.status(2).turbo.has_value());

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

    for (s32 i = 0; i < 300 && scene.animator(0)->turboing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE_FALSE(scene.animator(0)->turboing());
    REQUIRE(scene.roster().turboMeter(0)->held() < 5.0f);

    scene.update(1.0 / 60.0, strike);
    REQUIRE_FALSE(scene.animator(0)->guarding());
    REQUIRE(scene.animator(0)->throwing());
    scene.close();

    member.turbo = 45.0f;
    const std::vector<PartyMember> again{member};
    REQUIRE(scene.open(device, context, world, again, options));
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const f32 before = scene.roster().turboMeter(0)->held();
    scene.update(1.0 / 60.0, strike);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::TurboStrong);
    for (s32 i = 0; i < 300 && scene.animator(0)->turboing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.roster().turboMeter(0)->held() < before - TurboMeter::kStrongCost + 0.1f);
    REQUIRE(scene.roster().turboMeter(0)->held() > before - TurboMeter::kStrongCost - 0.1f);

    PlayScene::Inputs holding{};
    holding[0].turbo = true;
    holding[0].defendPressed = true;
    scene.update(1.0 / 60.0, holding);
    REQUIRE_FALSE(scene.animator(0)->turboing());
    REQUIRE(scene.animator(0)->guarding());
    for (s32 i = 0; i < 60 && scene.animator(0)->guarding(); ++i) {
        scene.update(1.0 / 60.0, still);
    }

    const f32 fed = scene.roster().turboMeter(0)->held();
    scene.awardExperience(0, 400);
    REQUIRE(scene.roster().turboMeter(0)->held() > fed + 9.9f);
    REQUIRE(scene.actor(0)->save().experience() == 400);
    PlayScene::Inputs tap{};
    tap[0].chargePressed = true;
    const f32 left = scene.roster().turboMeter(0)->held();
    REQUIRE(left >= TurboMeter::kShoveFrom);
    scene.update(1.0 / 60.0, tap);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::Shove);
    for (s32 i = 0; i < 20; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.roster().turboMeter(0)->held() < left - 4.0f);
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
    options.position = Vec3{13.8f, 0.2f, 1.2f};
    options.yaw = kScenePi;
    PlayScene scene;
    const std::vector<PartyMember> party{member};
    REQUIRE(scene.open(device, context, world, party, options));
    usize barrel = scene.fixtures().barrels().size();
    for (usize i = 0; i < scene.fixtures().barrels().size(); ++i) {
        const Vec3 at = scene.fixtures().barrels().barrel(i).figure.position();
        if (scene.fixtures().barrels().standing(i) && std::abs(at.x - 13.8f) < 0.5f &&
            std::abs(at.z + 2.8f) < 0.5f) {
            barrel = i;
        }
    }
    REQUIRE(barrel < scene.fixtures().barrels().size());
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }

    PlayScene::Inputs strike{};
    strike[0].turbo = true;
    strike[0].attack = true;
    strike[0].turboAttackPressed = true;
    const f32 before = scene.roster().turboMeter(0)->held();
    scene.update(1.0 / 60.0, strike);
    REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::TurboStrong);
    bool struck = false;
    f32 darkest = 0.0f;
    f32 brightest = 0.0f;
    for (s32 i = 0; i < 300 && scene.fixtures().barrels().standing(barrel); ++i) {
        scene.update(1.0 / 60.0, still);
        struck = struck || scene.combat().strikes().count() > 0;
        darkest = std::min(darkest, world.ambientOffset());
        brightest = std::max(brightest, scene.runtime(0)->glow.level());
    }
    REQUIRE(struck);

    REQUIRE(brightest == BodyGlow::kStrike);

    REQUIRE(scene.overlay().hud().help().id() == 57);
    REQUIRE(scene.overlay().hud().help().lines() == std::vector<std::string>{"FIRE ARC"});
    REQUIRE(scene.party()[0].helpHeard == std::vector<s32>{57});
    REQUIRE(darkest < -0.39f);
    REQUIRE(darkest > -0.41f);
    REQUIRE(world.lighting().ambient.x < world.level()->ambient);
    REQUIRE_FALSE(scene.fixtures().barrels().standing(barrel));
    REQUIRE(scene.roster().turboMeter(0)->held() < before - TurboMeter::kStrongCost + 3.0f);
    REQUIRE(scene.actor(0)->save().health() == 400);
    for (s32 i = 0; i < 240; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(world.ambientOffset() == 0.0f);
    REQUIRE(scene.runtime(0)->glow.level() == 0.0f);
    scene.close();

    member.turbo = 50.0f;
    const std::vector<PartyMember> again{member};
    REQUIRE(world.load(device, root, *levels.byName("G1")));
    REQUIRE(scene.open(device, context, world, again, options));
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const Vec3 from = scene.actor(0)->position();
    const s32 whole = scene.fixtures().barrels().barrel(barrel).health;
    PlayScene::Inputs tap{};
    tap[0].chargePressed = true;
    scene.update(1.0 / 60.0, tap);
    REQUIRE(scene.animator(0)->shoving());
    for (s32 i = 0; i < 120 && scene.animator(0)->shoving(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    const Vec3 to = scene.actor(0)->position();
    REQUIRE(from.z - to.z > 1.5f);
    REQUIRE(scene.fixtures().barrels().barrel(barrel).health < whole);
    scene.close();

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
    striker.progress().fightAdd = static_cast<f32>(kMaxStat);
    CharacterSave struck;
    struck.progress().health = 2000;
    struck.progress().armorAdd = static_cast<f32>(kMaxStat);
    const std::array party{PartyMember{kStriker, striker}, PartyMember{kStruck, struck}};
    PlayOptions options;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
        scene.update(1.0 / 60.0, {});
    }
    REQUIRE_FALSE(awaitingEntrance(scene));

    REQUIRE(scene.relocate(Vec3{18.8f, 0.2f, 0.7f}));
    REQUIRE(scene.noclipMove(kStriker, Vec3{0}, kScenePi * 0.5f));
    REQUIRE(scene.noclipMove(kStruck, Vec3{0}, -kScenePi * 0.5f));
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
            REQUIRE(scene.animator(0) != nullptr);
            const f32 before = scene.roster().turboMeter(0)->held();
            scene.update(1.0 / 60.0, strike);
            REQUIRE(scene.animator(0)->action() == (full ? PlayerAnimator::Action::TurboFull
                                                         : PlayerAnimator::Action::TurboStrong));
            usize strikes = 0;
            usize effects = 0;
            for (s32 i = 0; i < 600 && scene.animator(0)->turboing(); ++i) {
                scene.update(1.0 / 60.0, still);
                strikes = std::max(strikes, scene.combat().strikes().count());
                effects = std::max(effects, scene.combat().effects().count());
            }
            REQUIRE_FALSE(scene.animator(0)->turboing());
            REQUIRE(strikes >= 1);
            REQUIRE(effects >= 1);
            const f32 cost = full ? TurboMeter::kFullCost : TurboMeter::kStrongCost;
            REQUIRE(scene.roster().turboMeter(0)->held() < before - cost + 8.0f);
            scene.close();
        }
    }
}
