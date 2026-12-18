#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>

#include "engine/assets/StringTable.h"
#include "engine/assets/WorldData.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/AssetLocator.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "PlaySceneFixture.h"
#include "game/characters/ClassData.h"
#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/TowerAccess.h"
#include "game/players/PlayerControls.h"
#include "game/players/TurboMeter.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/tower/LevelBeaten.h"
#include "game/widgets/ScrollBox.h"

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
    REQUIRE(scene.roster().size() == 2);
    REQUIRE(scene.actor(0) == nullptr);
    REQUIRE(scene.actor(2) == nullptr);
    REQUIRE(scene.actor(3) != nullptr);
    REQUIRE(scene.actor(1) != nullptr);
    REQUIRE(scene.actor(3)->save().name == "THREE");
    REQUIRE(scene.actor(1)->save().name == "ONE");
    REQUIRE(scene.roster().turboMeter(3)->held() == Approx(80.0f));
    REQUIRE(scene.roster().turboMeter(1)->held() == Approx(20.0f));
    REQUIRE(scene.memberFigureDirectory(usize{0}) == scene.roster().seatFigureDirectory(s32{3}));
    REQUIRE(scene.memberFigureDirectory(usize{1}) == scene.roster().seatFigureDirectory(s32{1}));

    const auto positionBeforeSave = scene.actor(3)->position();
    const auto characterBeforeSave = scene.actor(3)->save().toJson();
    scene.setSaveSlot(3, 5);
    scene.setSaveSlot(0, 6);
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

    REQUIRE(scene.actor(3)->save().health() == std::lround(remaining));
    REQUIRE(scene.runtime(3) != nullptr);
    REQUIRE(static_cast<f32>(scene.actor(3)->save().health()) + scene.runtime(3)->healthFraction ==
            Approx(remaining));
    REQUIRE(scene.actor(1)->save().health() == 700);
    REQUIRE_FALSE(scene.roster().fallen(1));
    const auto expectedExperience =
        second.experience() + static_cast<s32>(250.0f * world.level()->tuning.experienceScale(
                                                            experienceLevel(second.experience())));
    scene.awardExperience(1, 250);
    REQUIRE(scene.actor(1)->save().experience() == expectedExperience);
    REQUIRE(scene.actor(3)->save().experience() == first.experience());
    scene.awardExperience(1, 0, true);
    scene.awardExperience(1, 0, false);
    REQUIRE(scene.levelResults().size() == 2);
    REQUIRE(scene.levelResults()[1].player == 1);
    REQUIRE(scene.levelResults()[1].totals[1] == 2);
    REQUIRE(scene.levelResults()[1].totals[2] == expectedExperience - second.experience());
    scene.hurtPlayer(3, 1000.0f, HurtKind::Burn);
    REQUIRE(scene.roster().fallen(3));
    REQUIRE_FALSE(scene.roster().fallen(1));
    REQUIRE(scene.levelResults().size() == 1);
    REQUIRE(scene.levelResults()[0].player == 1);
    REQUIRE(scene.roster().turboMeter(3)->held() == 0.0f);
    REQUIRE(scene.roster().turboMeter(1)->held() > 20.0f);
    const auto carried = scene.party();
    REQUIRE(carried.size() == 2);
    REQUIRE(carried[0].player == 3);
    REQUIRE(carried[0].slot == std::optional<usize>{7});
    REQUIRE(carried[0].fallen);
    REQUIRE(carried[0].save.health() == 300);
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
    REQUIRE_FALSE(scene.canJoin(0));
    scene.hurtPlayer(1, 10000.0f, HurtKind::Burn);
    REQUIRE_FALSE(scene.gameOver().active());
    REQUIRE_FALSE(scene.canPause(1));

    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 i = 0; i < 1200 && outcome == PlayOutcome::Running; ++i) {
        outcome = scene.update(1.0 / 60.0, still);
    }
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(scene.destination().isTower());
    REQUIRE_FALSE(scene.gameOver().active());
    REQUIRE(scene.levelResults().empty());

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

    CharacterSave replacement = first;
    replacement.name = "ZERO";
    replacement.progress().health = 400;
    const std::vector<PartyMember> next{PartyMember{0, replacement, std::nullopt, false, 5.0f, {}}};
    REQUIRE(scene.open(device, context, world, next, options));
    REQUIRE(scene.roster().size() == 1);
    REQUIRE_FALSE(scene.gameOver().active());
    REQUIRE(scene.actor(3) == nullptr);
    REQUIRE(scene.actor(1) == nullptr);
    REQUIRE(scene.animator(3) == nullptr);
    REQUIRE(scene.roster().turboMeter(3) == nullptr);
    REQUIRE(scene.actor(0)->save().name == "ZERO");
    REQUIRE(scene.actor(0)->save().health() == 400);
    REQUIRE_FALSE(scene.roster().fallen(0));
    REQUIRE(scene.roster().turboMeter(0)->held() == 5.0f);
    REQUIRE_FALSE(scene.party()[0].slot.has_value());
    REQUIRE(scene.party()[0].helpHeard.empty());
    scene.close();
    REQUIRE(scene.roster().empty());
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
    save.character = 0;
    save.color = 1;
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayScene scene;
    REQUIRE_FALSE(scene.isOpen());
    REQUIRE(scene.open(device, context, world, party));
    REQUIRE(scene.isOpen());
    REQUIRE(world.built());
    REQUIRE(scene.roster().size() == 1);
    REQUIRE(scene.actor(1) == nullptr);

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

    REQUIRE(std::abs(std::remainder(actor->yaw() - start->rotation.y, 2.0f * kScenePi)) < 1e-4f);
    REQUIRE(scene.camera().marker() >= 0);
    REQUIRE(scene.dialogue().sumner().loaded());

    for (usize i = 0; i < world.layout().objects().size(); ++i) {
        if (world.layout().objects()[i].name == "L1XPUPPERLIGHTR") {
            REQUIRE(world.objectAlpha(i) == 0.0f);
        }
    }

    PlayScene::Inputs inputs{};
    inputs[0].move = MoveInput{Vec2{0.0f, 1.0f}, 1.0f};

    const Vec3 spawn = actor->position();
    REQUIRE(scene.spawning());
    REQUIRE(scene.travel().arrival().effectCount() == 1);
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::None);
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

            REQUIRE(scene.animator(0) != nullptr);
            REQUIRE(scene.animator(0)->action() == PlayerAnimator::Action::Start);
            REQUIRE(scene.animator(0)->player().frame() > 0.0f);
        }
    }
    REQUIRE_FALSE(scene.spawning());
    REQUIRE(spawnTicks >= StartCamera::kHoldTicks);
    REQUIRE(spawnTicks < StartCamera::kHoldTicks + 120);
    REQUIRE(scene.viewCamera().position == scene.camera().camera().position);
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::Scroll);
    const ScrollBox& scroll = scene.scroll();
    REQUIRE(scroll.active());
    REQUIRE(scroll.pageCount() == 5);

    REQUIRE(world.placedItems().revealing());
    const PlayScene::Inputs still{};
    PlayScene::Inputs accept{};
    accept[0].menu.select = true;

    PlayScene::Inputs back{};
    back[0].menu.back = true;
    REQUIRE(scene.update(1.0 / 60.0, back) == PlayOutcome::Running);
    REQUIRE(scroll.active());
    for (usize page = 0; page < scroll.pageCount(); ++page) {
        REQUIRE(scroll.page() == page);
        REQUIRE_FALSE(scene.canPause(0));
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

    REQUIRE(scroll.burning());
    for (s32 i = 0; i < 60 && scene.dialogue().welcome().intro() == PlayScene::Intro::Scroll; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::Crystal);
    scene.update(1.0 / 60.0, still);
    REQUIRE(scene.dialogue().sumner().gesturing());
    REQUIRE(scene.viewCamera().position != scene.camera().camera().position);
    s32 heldTicks = 0;
    while (scene.dialogue().welcome().intro() == PlayScene::Intro::Crystal && heldTicks < 400) {
        scene.update(1.0 / 60.0, inputs);
        ++heldTicks;
        REQUIRE(actor->position() == spawn);
    }
    REQUIRE(heldTicks >= PlayScene::kCrystalTicks - 1);
    REQUIRE(heldTicks <= PlayScene::kCrystalTicks);
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::Done);

    REQUIRE_FALSE(world.placedItems().revealing());
    REQUIRE(sumnerBeamAlpha(world) == 0.0f);
    REQUIRE(scene.viewCamera().position == scene.camera().camera().position);

    const Vec3 before = actor->position();
    const Vec3 cameraBefore = scene.camera().camera().position;
    for (s32 i = 0; i < 30; ++i) {
        REQUIRE(scene.update(1.0 / 60.0, inputs) == PlayOutcome::Running);
    }
    REQUIRE(glm::distance(actor->position(), before) > 1.0f);
    REQUIRE(glm::distance(scene.camera().camera().position, cameraBefore) > 0.1f);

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

    if (AssetLocator(root).find("audio/COMMON.vbk")) {
        REQUIRE(mostVoices > (hasStream ? 1U : 0U));
    }
    REQUIRE(scene.animator(1) == nullptr);

    scene.render(device, makeScreenProjection(640.0f, 448.0f), 640.0f, 448.0f);
    REQUIRE(device.draws.size() > 10);

    PlayScene::Inputs leave{};
    leave[0].menu.back = true;
    REQUIRE(scene.update(1.0 / 60.0, leave) == PlayOutcome::Running);
    REQUIRE(scene.isOpen());
    const SoundHandle music = scene.music();
    scene.close();
    REQUIRE_FALSE(scene.isOpen());
    REQUIRE(scene.roster().empty());
    REQUIRE(scene.music() == kNoSound);
    if (hasStream) {
        sounds.update();
        REQUIRE_FALSE(sounds.isPlaying(music));
    }

    CharacterSave veteran = save;
    veteran.progress().experience = 500;
    PlayScene again;
    REQUIRE(again.open(device, context, world, std::vector<PartyMember>{PartyMember{0, veteran}}));
    REQUIRE(again.dialogue().welcome().intro() == PlayScene::Intro::None);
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
    options.position = Vec3{19.3f, -2.0f, -62.0f};
    options.yaw = 1.0f;
    options.welcome = false;
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::None);

    REQUIRE(scene.spawning());
    REQUIRE_FALSE(scene.canJoin(1));
    REQUIRE_FALSE(scene.startCamera().active());
    REQUIRE(scene.viewCamera().position == scene.camera().camera().position);
    const PlayerActor* actor = scene.actor(0);
    REQUIRE(actor != nullptr);
    REQUIRE(actor->position().x == Approx(19.3f));
    REQUIRE(actor->position().z == Approx(-62.0f));
    REQUIRE(actor->yaw() == Approx(1.0f));

    REQUIRE(scene.roster().seatFigureDirectory(0).has_value());
    REQUIRE(scene.roster().seatFigureDirectory(0)->filename() == "YEL00");
    REQUIRE(scene.roster().weaponHeld(0));

    REQUIRE(sumnerBeamAlpha(world) == 0.0f);

    REQUIRE(actor->save().progress().crystals[1] == 0);
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < PlayScene::kSpawnTicks + 4; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(actor->save().progress().crystals[1] >= 1);

    REQUIRE_FALSE(scene.spawning());
    REQUIRE(scene.canJoin(1));
    REQUIRE_FALSE(scene.canJoin(0));
    REQUIRE(world.placedItems().visibleCount() < 15);
    REQUIRE_FALSE(world.placedItems().revealing());

    REQUIRE(scene.pickups().cards().size() == 1);
    REQUIRE(scene.pickups().cards()[0].player == 0);
    REQUIRE(scene.pickups().cards()[0].texture == PickupHud::kCrystalCard);
    REQUIRE(scene.pickups().counts(0)[0].showing());
    REQUIRE(scene.pickups().counts(0)[0].count == actor->save().progress().crystals[1]);
    REQUIRE(scene.pickups().counts(0)[0].total == 15);

    scene.close();
    options.welcome = true;
    save.progress().experience = 500;
    const std::vector<PartyMember> veterans{PartyMember{0, save}};
    REQUIRE(scene.open(device, context, world, veterans, options));
    REQUIRE(scene.spawning());
    for (s32 i = 0; i < PlayScene::kSpawnTicks; ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::Scroll);
    scene.close();

    options.welcome = false;
    options.position = Vec3{82.0f, 10.0f, 161.0f};
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.audio().ambience().size() == 53);
    REQUIRE(scene.audio().ambience().playingCount() == 0);
    scene.update(1.0 / 60.0, still);
    REQUIRE(scene.audio().ambience().playingCount() >= 1);
    scene.pauseGameplaySounds();
    CHECK(scene.audio().ambience().playingCount() == 0);
    scene.update(1.0 / 60.0, still);
    CHECK(scene.audio().ambience().playingCount() >= 1);
    scene.close();
    REQUIRE(scene.audio().ambience().size() == 0);

    REQUIRE(scene.open(device, context, world, party, options));
    const Vec3 lectern = scene.dialogue().sumner().position();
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
    REQUIRE(world.objectAlpha(windowIndex) == 0.0f);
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
        save.progress().promotedLevel = 29;
    } else {
        save.progress().relics.addRune(0);
    }
    const std::vector<PartyMember> party{PartyMember{0, save}};
    PlayOptions options;
    options.welcome = false;
    options.arriving = true;
    options.arrivalWorld = static_cast<u32>(throne->realmId);
    options.beaten = LevelBeaten{throne->realmId, throne->index};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    CHECK(scene.dialogue().levelBeaten() == options.beaten);
    const auto ceremony = [&] {
        return promotion ? scene.travel().promotion().active() : scene.travel().relics().active();
    };
    REQUIRE(ceremony());
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 1200 && scene.spawning(); ++i) {
        REQUIRE_FALSE(scene.scroll().active());
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.spawning());

    REQUIRE(scene.scroll().active());
    CHECK(scene.scroll().pageCount() == 2);
    REQUIRE_FALSE(scene.scroll().lines().empty());
    CHECK(scene.scroll().lines().front() == "The spirit of Garm has absorbed the");
    CHECK(scene.dialogue().welcome().intro() == PlayScene::Intro::None);

    PlayScene::Inputs walk{};
    walk[0].move = MoveInput{Vec2{0.0f, 1.0f}, 1.0f};
    const Vec3 position = scene.actor(0)->position();
    const auto heldBehind = [&] {
        REQUIRE(scene.actor(0)->position() == position);
        REQUIRE(ceremony());
        REQUIRE_FALSE(scene.travel().cinematicBars());
        REQUIRE(scene.hudVisible());
        REQUIRE_FALSE(scene.travel().relicCeremonyOn());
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

    for (s32 i = 0; i < 300 && scene.scroll().active(); ++i) {
        heldBehind();
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.scroll().active());
    scene.update(step, still);
    CHECK(scene.travel().cinematicBars());
    CHECK(scene.travel().relicCeremonyOn() == !promotion);
    for (s32 i = 0; i < 4000 && ceremony(); ++i) {
        scene.update(step, still);
    }
    REQUIRE_FALSE(ceremony());
    CHECK_FALSE(scene.scroll().active());
    scene.close();
    CHECK_FALSE(scene.dialogue().levelBeaten().has_value());
}

TEST_CASE("back from beating Garm, Sumner tells the party once that his gateways have woken",
          "[game][screens][welcome][gateways][assets]") {
    const f64 step = GENERATE(1.0 / 30.0, 1.0 / 60.0);
    CAPTURE(step);
    GatewayTower tower;
    PlayScene& scene = tower.scene;
    tower.arrive(std::vector{PartyMember{0, garmBeaten("AB")}}, step);

    CHECK(tower.gateways.asks == 1);

    REQUIRE(tower.tellingGateways());
    REQUIRE(scene.scroll().page() == 0);
    const usize pages = scene.scroll().pageCount();
    CHECK(pages == 3);
    CHECK(scene.party()[0].save.gatewaysAnnounced);
    CHECK(scene.runtime(0)->entrySave.gatewaysAnnounced);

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

    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 300 && scene.scroll().active(); ++i) {
        REQUIRE(scene.actor(0)->position() == position);
        scene.update(step, still);
    }
    REQUIRE_FALSE(scene.scroll().active());
    CHECK(scene.canPause(0));
    CHECK(scene.canJoin(1));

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

    tower.gateways.offered[0].usable = false;
    tower.arrive(party, step);
    CHECK_FALSE(tower.scene.scroll().active());
    party = tower.scene.party();
    CHECK_FALSE(party[0].save.gatewaysAnnounced);

    tower.gateways.offered[1].usable = true;
    tower.arrive(party, step);
    REQUIRE(tower.tellingGateways());
    tower.readThrough(step);
    party = tower.scene.party();
    CHECK(party[0].save.gatewaysAnnounced);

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

    tower.arrive(std::vector{PartyMember{0, unbeaten}}, step);
    CHECK_FALSE(tower.scene.scroll().active());
    CHECK(tower.gateways.asks == 0);

    const std::vector<PartyMember> mixed{PartyMember{0, garmBeaten("AB")},
                                         PartyMember{1, unbeaten}};
    tower.arrive(mixed, step, backFromGarm(), false);
    CHECK_FALSE(tower.scene.scroll().active());
    CHECK_FALSE(tower.scene.party()[0].save.gatewaysAnnounced);
    CHECK(tower.gateways.asks == 0);

    const PlayOptions back = tower.scene.reentry();
    CHECK_FALSE(back.gatewayScroll);
    tower.arrive(mixed, step, back);
    CHECK_FALSE(tower.scene.scroll().active());
    CHECK(tower.gateways.asks == 0);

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

    REQUIRE(scene.scroll().active());
    REQUIRE(scene.dialogue().look());
    CHECK(scene.scroll().pageCount() == 2);
    CHECK_FALSE(scene.party()[0].save.gatewaysAnnounced);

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

    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::Scroll);
    PlayScene::Inputs accept{};
    accept[0].menu.select = true;
    for (s32 i = 0; i < 2000 && scene.dialogue().welcome().intro() == PlayScene::Intro::Scroll;
         ++i) {
        REQUIRE_FALSE(scene.canJoin(1));
        scene.update(step, i % 20 == 19 ? accept : still);
    }
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::Crystal);
    for (s32 i = 0; i < 1200 && scene.dialogue().welcome().intro() == PlayScene::Intro::Crystal;
         ++i) {
        REQUIRE_FALSE(scene.canJoin(1));
        scene.update(step, still);
    }
    REQUIRE(scene.dialogue().welcome().intro() == PlayScene::Intro::Done);

    CHECK(scene.canJoin(1));
    CHECK_FALSE(scene.canJoin(0));
    scene.close();
}
