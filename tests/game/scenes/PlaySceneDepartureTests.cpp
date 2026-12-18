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
#include "game/level/ItemFigure.h"
#include "game/players/PlayerControls.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/widgets/ScrollBox.h"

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

        for (s32 i = 0; i < 200 && scene.scroll().active(); ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE_FALSE(scene.scroll().active());
        REQUIRE(scene.audio().fieldSound() == kNoSound);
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

        for (s32 i = 0; i < 400 && awaitingEntrance(scene); ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE_FALSE(awaitingEntrance(scene));
        const Vec3 forward = glm::normalize(step(Vec2{0.0f, 1.0f}, 6));
        const Vec3 right = glm::normalize(step(Vec2{1.0f, 0.0f}, 6));
        for (s32 i = 0; i < 900 && scene.audio().fieldSound() == kNoSound; ++i) {
            const Vec3 to = gate - actor->position();
            step(glm::normalize(Vec2{glm::dot(to, right), glm::dot(to, forward)}), 1);
        }
        const SoundHandle hum = scene.audio().fieldSound();
        REQUIRE(hum != kNoSound);
        REQUIRE(sounds.isPlaying(hum));
        for (s32 i = 0; i < 120 && scene.audio().fieldSound() != kNoSound; ++i) {
            scene.update(1.0 / 60.0, still);
        }
        REQUIRE(scene.audio().fieldSound() == kNoSound);
        REQUIRE_FALSE(sounds.isPlaying(hum));
        scene.close();
    }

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
    REQUIRE(scene.pickups().cards().size() == 3);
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
    options.position = Vec3{10.7f, 10.2f, -60.5f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, first}, PartyMember{1, second}};
    REQUIRE(scene.open(device, context, world, party, options));

    REQUIRE(world.placeItem(device, "RUNEC2", scene.actor(0)->position()));
    REQUIRE(world.placeItem(device, "GARGEAGL", scene.actor(0)->position()));
    const PlayScene::Inputs still{};
    const Relics& mine = scene.actor(0)->save().progress().relics;
    const Relics& theirs = scene.actor(1)->save().progress().relics;
    for (s32 i = 0; i < 400 && mine.runeCount() + theirs.runeCount() == 0; ++i) {
        scene.update(1.0 / 60.0, still);
    }

    REQUIRE(mine.hasRune(7));
    REQUIRE(theirs.hasRune(7));
    REQUIRE(mine.gargoylePieces[1] == 1);
    REQUIRE(theirs.gargoylePieces[1] == 1);
    REQUIRE_FALSE(scene.scroll().active());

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
    REQUIRE(mine == before);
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
    CHECK(scene.overlay().hud().help().showing() == !inTower);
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

        REQUIRE(leavingFrames >= 118);
        REQUIRE(leavingFrames <= 125);
        REQUIRE(scene.travel().transition().covering());
        REQUIRE(scene.destination().name == "G1");
        REQUIRE(scene.destination().realmId == 7);
        REQUIRE(scene.party().size() == 1);
        REQUIRE(scene.party()[0].save.gold == 321);
    }

    const std::vector<PartyMember> party = scene.party();
    const LevelRef fields = scene.destination();
    scene.close();
    REQUIRE(world.load(device, root, fields));
    REQUIRE_FALSE(world.isTower());
    REQUIRE(world.ref().title == "Fields");
    REQUIRE(world.level() != nullptr);
    REQUIRE(world.placedItems().size() > 100);
    PlayOptions arrive;
    arrive.welcome = true;
    arrive.arrivalWorld = LevelRef::kTowerRealm;
    arrive.arriving = true;
    REQUIRE(scene.open(device, context, world, party, arrive));

    REQUIRE_FALSE(scene.travel().transition().showing());
    for (s32 i = 0; i < 60; ++i) {
        scene.update(1.0 / 60.0, PlayScene::Inputs{});
    }
    REQUIRE_FALSE(scene.travel().transition().showing());
    REQUIRE_FALSE(scene.dialogue().sumner().loaded());
    REQUIRE(scene.portals().size() == 1);
    REQUIRE(scene.portals().portal(0).tag == "g2");
    REQUIRE(scene.actor(0) != nullptr);
    const Vec3 entrance = scene.actor(0)->position();
    REQUIRE(glm::distance(entrance, Vec3{24.4f, 0.0f, 2.5f}) < 3.0f);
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
    REQUIRE(world.load(device, root));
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

    PlayScene::Inputs use;
    use[0].usePotion = true;
    REQUIRE(scene.update(1.0 / 60.0, use) == PlayOutcome::Running);
    REQUIRE(scene.overlay().hud().help().showing());
    REQUIRE(scene.overlay().hud().help().id() == HelpMessages::kNoPotion);
    for (s32 frame = 0; frame < 120 && !scene.leaving(); ++frame) {
        REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    }
    REQUIRE(scene.leaving());

    REQUIRE(scene.update(1.0 / 60.0, {}) == PlayOutcome::Running);
    CHECK_FALSE(scene.overlay().hud().help().showing());
    CHECK(std::ranges::find(scene.actor(0)->save().helpSeen, HelpMessages::kNoPotion) !=
          scene.actor(0)->save().helpSeen.end());
}

TEST_CASE("portal departure finishes a teammate's death and accepts that player's tower choice",
          "[game][screens][assets][portal-travel][multiplayer]") {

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
    inputs[1].menu.back = true;
    inputs[1].attack = true;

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

    auto stageSave = scene.actor(0)->save();
    stageSave.gold += 250;
    stageSave.progress().experience += 500;
    REQUIRE(scene.replaceSave(0, stageSave));
    bool heardFlame = false;
    s32 departing = 0;
    PlayOutcome outcome = PlayOutcome::Running;
    std::array<f32, 1600> samples{};
    for (s32 tick = 0; tick < 900 && outcome == PlayOutcome::Running; ++tick) {
        outcome = scene.update(1.0 / 60.0, {});
        heardFlame |= scene.audio().exitFlameOn();
        if (scene.leaving()) {
            ++departing;
            CHECK_FALSE(scene.audio().exitFlameOn());
        }
        mixer.mix(samples);
        sounds.update();
    }
    REQUIRE(heardFlame);

    REQUIRE(departing >= 118);
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(scene.destination().name == arena);
    REQUIRE(scene.destination().index == 1);
    REQUIRE_FALSE(scene.destination().isTower());
    const auto stageResults = scene.levelResults();
    REQUIRE(stageResults.size() == 1);
    auto travelers = scene.party();
    REQUIRE(travelers.front().resultsCheckpoint);
    scene.close();
    REQUIRE(world.load(device, root, *levels.byName(arena)));
    REQUIRE(scene.open(device, context, world, travelers));

    auto bossSave = scene.actor(0)->save();
    bossSave.gold += 175;
    bossSave.progress().experience += 900;
    REQUIRE(scene.replaceSave(0, bossSave));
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

    options.position = Vec3{13.2f, 10.2f, -59.0f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save, 3}};
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.fixtures().chests().size() == 28);
    REQUIRE(scene.fixtures().gates().size() == 2);
    REQUIRE(scene.fixtures().traps().size() == 25);
    const PlayScene::Inputs still{};
    const Inventory& carried = scene.actor(0)->save().progress().inventory;
    for (s32 i = 0; i < 400 && carried.potions.empty(); ++i) {
        scene.update(1.0 / 60.0, still);
    }
    REQUIRE(carried.keys == 0);
    REQUIRE(carried.potions.size() == 1);

    bool opened = false;
    for (usize i = 0; i < scene.fixtures().chests().size(); ++i) {
        const Chests::Chest& chest = scene.fixtures().chests().chest(i);
        opened = opened || (chest.state == Chests::kOpen && chest.gone);
        if (chest.shown && !chest.gone) {
            REQUIRE(chest.box.pushOut(scene.actor(0)->position(), scene.actor(0)->radius()) ==
                    scene.actor(0)->position());
        }
    }
    REQUIRE(opened);

    const std::vector<PartyMember> after = scene.party();
    REQUIRE(after.size() == 1);
    REQUIRE(after[0].slot == std::optional<usize>{3});
    REQUIRE(after[0].save.progress().inventory.potions.size() == 1);
    scene.close();

    s32 openedWalking = 0;
    for (s32 heading = 0; heading < 8; ++heading) {
        CharacterSave walker;
        walker.name = "AB";
        walker.progress().inventory.keys = 1;
        options.position = Vec3{10.7f, 10.2f, -60.5f};
        const std::vector<PartyMember> alone{PartyMember{0, walker}};
        REQUIRE(scene.open(device, context, world, alone, options));
        PlayScene::Inputs walking{};
        const f32 angle = static_cast<f32>(heading) * 0.7853982f;
        walking[0].move.direction = Vec2{std::cos(angle), std::sin(angle)};
        walking[0].move.magnitude = 1.0f;
        for (s32 i = 0; i < 240; ++i) {
            scene.update(1.0 / 60.0, walking);
            const PlayerActor& walkerNow = *scene.actor(0);
            for (const Obstacle& box : scene.fixtures().chests().obstacles()) {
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
    options.position = Vec3{13.2f, 10.2f, -59.0f};
    PlayScene scene;
    const std::vector<PartyMember> party{PartyMember{0, save, 3}};
    REQUIRE(scene.open(device, context, world, party, options));

    bool spikes = false;
    for (usize i = 0; i < scene.fixtures().traps().size(); ++i) {
        spikes = spikes || scene.fixtures().traps().trap(i).damage == 10.0f;
    }
    REQUIRE(spikes);
    REQUIRE(scene.fixtures().barrels().size() > 40);
    const PlayScene::Inputs still{};
    for (s32 i = 0; i < 300 && !scene.overlay().hud().help().showing(); ++i) {
        scene.update(1.0 / 60.0, still);
    }

    REQUIRE(scene.overlay().hud().help().showing());
    REQUIRE(scene.overlay().hud().help().id() == HelpMessages::kChestNeedsKey);
    REQUIRE(scene.overlay().hud().help().lines().size() == 2);
    REQUIRE(scene.actor(0)->save().helpSeen == std::vector<s32>{HelpMessages::kChestNeedsKey});

    usize holder = scene.fixtures().barrels().size();
    for (usize i = 0; i < scene.fixtures().barrels().size(); ++i) {
        const Breakables::Barrel& barrel = scene.fixtures().barrels().barrel(i);
        if (barrel.kind == BreakableStrike::Kind::Holding && barrel.shown &&
            std::abs(barrel.figure.position().x + 42.8f) < 0.5f) {
            holder = i;
        }
    }
    REQUIRE(holder < scene.fixtures().barrels().size());
    const usize lying = world.placedItems().size();
    const Vec3 at = scene.fixtures().barrels().barrel(holder).figure.position();
    scene.blast(at, 3.0f, 30.0f);
    REQUIRE_FALSE(scene.fixtures().barrels().standing(holder));
    REQUIRE(world.placedItems().size() == lying + 1);
    REQUIRE(world.placedItems().item(lying).name == "KEYRING");
    REQUIRE(scene.actor(0)->save().health() == 300);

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
    REQUIRE_FALSE(scene.roster().fallen(0));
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
    REQUIRE(scene.roster().fallen(0));
    scene.hurtPlayer(0, 500.0f, HurtKind::Burn);
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 i = 0; i < 1200 && outcome == PlayOutcome::Running; ++i) {
        outcome = scene.update(1.0 / 60.0, still);
    }
    REQUIRE(outcome == PlayOutcome::Travel);
    REQUIRE(scene.destination().isTower());
    const std::vector<PartyMember> after = scene.party();
    REQUIRE(after.size() == 1);
    REQUIRE(after[0].fallen);
    REQUIRE(after[0].slot == std::optional<usize>{3});
    REQUIRE(after[0].save.health() == 300);
    REQUIRE(after[0].save.helpSeen == std::vector<s32>{HelpMessages::kChestNeedsKey});
    scene.close();
}
