#include <algorithm>
#include <cmath>
#include <limits>

#include "engine/audio/AudioMixer.h"
#include "engine/io/AssetLocator.h"

#include "LegendsDreamcastBossCompletionFixture.h"
#include "OpponentsSeam.h"
#include "expansions/dreamcast/bosses/LegendsDreamcastBosses.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/config/GameConfig.h"
#include "game/enemies/LevelOpponents.h"
#include "game/enemies/ScriptedOpponents.h"
#include "game/level/BossKinds.h"
#include "game/scenes/PlayScene.h"

TEST_CASE("Every shipped Dreamcast boss arena binds its own native boss placement",
          "[legends][dreamcast-boss-completion][dreamcast-bosses][assets]") {
    const auto root = nativeRootOrSkip();
    struct Arena {
        const char* map;
        const char* world;
        const char* archive;
        s32 native;
        s32 kind;
        Vec3 position;
        f32 yaw;
    };
    const std::array arenas{
        Arena{"levelb6",
              "mount",
              "dragon",
              26,
              boss_type::kDragon,
              {-3.4469852f, 31.02504f, -18.403734f},
              -.096192f},
        Arena{"levela5", "castle", "chimera", 27, boss_type::kChimera, {0, 24, -48}, 0},
        Arena{"levelc5", "desert", "djinn", 28, boss_type::kDjinn, {0, -.65f, .5f}, kPi / 2},
        Arena{"leveld5",
              "forest",
              "drider",
              29,
              boss_type::kDrider,
              {-52.75f, 61.25f, -121},
              .925025f},
        Arena{"levele2",
              "temple",
              "skorne1",
              32,
              boss_type::kSkorne1,
              {-.125f, -25.375f, -19.625f},
              0},
        Arena{
            "levelf2", "hell", "skorne2", 33, boss_type::kSkorne2, {0, -13.34375f, -10}, -.034905f},
    };
    for (const auto& arena : arenas) {
        CAPTURE(arena.map);
        const auto boss =
            legendsDreamcastBoss(readFile(root / "worlddata" / (std::string{arena.world} + ".wad")),
                                 readFile(root / "levels" / arena.map / "worlds.rom"), arena.map);
        REQUIRE(boss);
        CHECK(boss->nativeKind == arena.native);
        CHECK(boss->combat.kind == arena.kind);
        CHECK(boss->archive == arena.archive);
        CHECK(glm::distance(boss->combat.position, arena.position) < .0001f);
        CHECK(std::abs(boss->combat.yaw - arena.yaw) < .00001f);

        const BossFixture fixture{arena.map};
        REQUIRE(fixture.level->importedBoss());
        CHECK(fixture.level->importedBoss()->kind == arena.kind);
        CHECK(fixture.level->importedBoss()->position == boss->combat.position);
        CHECK_FALSE(fixture.level->dreamcastBossCeremony().running());
        CHECK_FALSE(fixture.level->destination());

        auto party = bossParty();
        fixture.level->initializeParty(party);
        BossPlayers players{party, boss->combat.position};
        std::vector<CharacterSave> expected;
        for (const auto* player : players.standing) {
            auto save = player->save();
            auto& progress = save.progress().legendsProgress(LegendsPlatform::Dreamcast);
            REQUIRE(progress.add(LegendsRelic::Shard, boss->nativeRealm));
            REQUIRE(progress.recordCompleted(arena.map));
            expected.push_back(std::move(save));
        }
        fixture.level->bossDefeated(boss->combat.position, players.standing);
        CHECK(fixture.level->dreamcastBossCeremony().stage() ==
              LegendsDreamcastBossCeremony::Stage::Waiting);
        CHECK(fixture.level->dreamcastBossCeremony().boss() == arena.native);
        CHECK(fixture.level->protectsParty());
        CHECK_FALSE(fixture.level->destination());

        for (usize index = 0; index < players.standing.size(); ++index) {
            CHECK(players.standing[index]->save() == expected[index]);
        }
        const s32 wait = fixture.level->dreamcastBossCeremony().ticksLeft();
        for (s32 repeat = 0; repeat < 64; ++repeat) {
            fixture.level->bossDefeated(boss->combat.position, players.standing);
        }
        CHECK(fixture.level->dreamcastBossCeremony().ticksLeft() == wait);
        for (usize index = 0; index < players.standing.size(); ++index) {
            CHECK(players.standing[index]->save() == expected[index]);
        }
    }
}

TEST_CASE("Dreamcast victory cannot be started by invalid or unowned callbacks",
          "[legends][dreamcast-boss-completion][assets]") {
    const BossFixture fixture{"levelb6"};
    auto party = bossParty();
    fixture.level->initializeParty(party);
    const auto* const boss = fixture.level->importedBoss();
    REQUIRE(boss);
    BossPlayers players{party, boss->position};
    const auto first = players.standing.front()->save();
    std::array<PlayerActor*, 3> absent{nullptr, nullptr, nullptr};
    fixture.level->bossDefeated(boss->position, {});
    fixture.level->bossDefeated(boss->position, absent);
    fixture.level->bossDefeated({0, std::numeric_limits<f32>::quiet_NaN(), 0}, players.standing);
    fixture.level->bossDefeated({std::numeric_limits<f32>::infinity(), 0, 0}, players.standing);
    CHECK_FALSE(fixture.level->dreamcastBossCeremony().running());
    CHECK_FALSE(fixture.level->protectsParty());
    CHECK_FALSE(fixture.level->destination());
    CHECK(players.standing.front()->save() == first);

    fixture.level->bossDefeated(boss->position, players.standing);
    CHECK(fixture.level->dreamcastBossCeremony().running());
    CHECK(players.standing.front()
              ->save()
              .progress()
              .legendsProgress(LegendsPlatform::Dreamcast)
              .has(LegendsRelic::Shard, 2));
}

TEST_CASE("Dreamcast boss victory completes its ceremony before returning to its own tower",
          "[legends][dreamcast-boss-completion][dreamcast-travel][assets]") {
    BossFixture fixture{"levelb6"};
    auto party = bossParty();
    const auto original = party;
    fixture.level->initializeParty(party);
    const auto* const boss = fixture.level->importedBoss();
    REQUIRE(boss);
    BossPlayers players{party, boss->position};
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    fixture.level->bindStrings(&strings);

    SECTION("quitting an undefeated arena is not a boss victory") {
        fixture.level->completeTravel(party);
        CHECK_FALSE(fixture.level->dreamcastBossCeremony().running());
        CHECK_FALSE(fixture.level->destination());
        for (usize index = 0; index < party.size(); ++index) {
            CHECK(party[index].save == original[index].save);
        }
    }
    SECTION("admitted victory and reload preserve only this campaign's reward") {
        fixture.level->bossDefeated(boss->position, players.standing);
        CHECK_FALSE(fixture.level->departure());
        CHECK_FALSE(fixture.level->destination());
        players.store(party);
        const auto awarded = party;

        fixture.level->completeTravel(party);
        for (usize index = 0; index < party.size(); ++index) {
            CHECK(party[index].save == awarded[index].save);
        }
        for (s32 tick = 0; tick < 299; ++tick) {
            fixture.step(players.standing);
        }
        CHECK(fixture.level->dreamcastBossCeremony().stage() ==
              LegendsDreamcastBossCeremony::Stage::Waiting);
        CHECK_FALSE(fixture.level->destination());
        bool captionSeen = false;
        for (s32 tick = 0; tick < 60 * 180 && !fixture.level->destination(); ++tick) {
            fixture.step(players.standing);
            captionSeen |= fixture.level->dreamcastBossCeremony().caption().has_value();
        }
        CHECK(captionSeen);
        REQUIRE(fixture.level->dreamcastBossCeremony().finished());
        REQUIRE(fixture.level->destination());
        CHECK(*fixture.level->destination() == "levelt1");
        const auto departure = fixture.level->departure();
        REQUIRE(departure);
        CHECK(departure->finished);
        CHECK(departure->keepVisible);
        CHECK_FALSE(departure->transportSound);
        players.store(party);
        fixture.level->completeTravel(party);
        const auto completed = party;
        for (s32 repeat = 0; repeat < 4; ++repeat) {
            fixture.level->bossDefeated(boss->position, players.standing);
            fixture.level->completeTravel(party);
            fixture.step(players.standing);
        }
        for (usize index = 0; index < party.size(); ++index) {
            CHECK(party[index].save == completed[index].save);
            CHECK(party[index].slot == original[index].slot);
            CHECK(party[index].save.progress().relics == original[index].save.progress().relics);
            CHECK(party[index].save.progress().levels == original[index].save.progress().levels);
            CHECK(party[index].save.progress().legendsProgress(LegendsPlatform::N64) ==
                  original[index].save.progress().legendsProgress(LegendsPlatform::N64));
            const auto& progress =
                party[index].save.progress().legendsProgress(LegendsPlatform::Dreamcast);
            CHECK(progress.has(LegendsRelic::Shard, 2) == !party[index].fallen);
            CHECK(progress.hasCompleted("levelb6") == !party[index].fallen);
            CHECK_FALSE(progress.hasCompleted("levelt1"));
            CHECK(progress.runestones == original[index]
                                             .save.progress()
                                             .legendsProgress(LegendsPlatform::Dreamcast)
                                             .runestones);
            CHECK(progress.obelisks == original[index]
                                           .save.progress()
                                           .legendsProgress(LegendsPlatform::Dreamcast)
                                           .obelisks);
            party[index].save = CharacterSave::fromJson(party[index].save.toJson());
            CHECK(party[index].save == completed[index].save);
        }
        const BossFixture tower{"levelt1"};
        tower.level->initializeParty(party);
        CHECK_FALSE(tower.level->importedBoss());
        CHECK_FALSE(tower.level->dreamcastBossCeremony().running());
        CHECK_FALSE(tower.level->destination());
    }
    SECTION("failed destination load keeps the reward and cannot trigger a reload loop") {
        fixture.level->bossDefeated(boss->position, players.standing);
        for (s32 tick = 0; tick < 60 * 180 && !fixture.level->destination(); ++tick) {
            fixture.step(players.standing);
        }
        REQUIRE(fixture.level->destination());
        players.store(party);
        const auto awarded = party;
        REQUIRE(fixture.level->cancelDeparture());
        for (s32 tick = 0; tick < 600; ++tick) {
            fixture.step(players.standing);
        }
        CHECK_FALSE(fixture.level->destination());
        fixture.level->completeTravel(party);
        for (usize index = 0; index < party.size(); ++index) {
            CHECK(party[index].save == awarded[index].save);
        }
    }
}

TEST_CASE("Dreamcast Dragon enters victory through the actual opponent death callback",
          "[legends][dreamcast-boss-completion][dreamcast-boss-integration][assets]") {
    BossFixture fixture{"levelb6"};
    const auto common = test::assetOrSkip("CRITTER").parent_path();
    const auto* const boss = fixture.level->importedBoss();
    REQUIRE(boss);
    CharacterSave save;
    save.name = "DRAGON";
    save.progress().health = 9000;
    save.progress().legendsProgress(LegendsPlatform::N64).shards = 0x40;
    std::array<PartyMember, 1> party;
    party[0].player = 0;
    party[0].save = save;
    fixture.level->initializeParty(party);
    LegendsTraversal traversal;
    traversal.open(fixture.map, 0, save);
    LevelWorld world;
    LevelRef ref;
    ref.realmId = -1;
    ref.name = "dreamcast:levelb6";
    REQUIRE(world.loadImported(
        fixture.device, common, ref,
        WorldLayout::fromDecoded({}, {}, fixture.map.minBounds, fixture.map.maxBounds),
        traversal.collision(), fixture.level));
    CHECK(world.level() == nullptr);
    ItemArchive weapons;
    REQUIRE(weapons.load(common / "WEAPONS"));
    EffectTrees effects;
    LevelSoundscape audio;
    audio.open(common, nullptr, nullptr);
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, save, nullptr, boss->position + Vec3{0, 0, 10}, 0);
    std::array visitors{&players[0].actor};
    LevelOpponents opponents;
    opponents.open({fixture.device, world, weapons, effects, audio, common}, players);
    REQUIRE(opponents.bosses().present());
    CHECK(opponents.bosses().view().kind == boss_type::kDragon);
    CHECK(opponents.bosses().view().alive);
    CHECK_FALSE(opponents.bosses().view().awake);

    test::OpponentScript events;
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.destroyedGenerator = [](s32) {};
    events.shake = [] {};
    events.help = [](s32, usize) { return false; };
    usize victories = 0;
    events.fallen = [&](const Vec3& position) {
        ++victories;
        fixture.level->bossDefeated(opponents.bosses().keySpot().value_or(position), visitors);
    };
    test::ScriptedOpponents host{events};
    const auto tick = [&] {
        const std::array subjects{
            CameraSubject{players[0].actor.position(), players[0].actor.followPoint(), 3}};
        fixture.level->capturePresentation();
        fixture.level->followCamera(subjects, kStep);
        fixture.level->update(kStep, false);
        opponents.update(1, kStep, players, {}, host, host, host);
    };
    fixture.level->resetCamera(
        std::array{CameraSubject{players[0].actor.position(), players[0].actor.followPoint(), 3}});
    for (s32 frame = 0; frame < 1800 && !opponents.bosses().view().awake; ++frame) {
        REQUIRE(opponents.bosses().position());
        players[0].actor.place(*opponents.bosses().position() + Vec3{0, 0, 10});
        tick();
    }
    REQUIRE(opponents.bosses().view().awake);
    CHECK(victories == 0);
    CHECK_FALSE(fixture.level->dreamcastBossCeremony().running());
    CHECK_FALSE(players[0]
                    .actor.save()
                    .progress()
                    .legendsProgress(LegendsPlatform::Dreamcast)
                    .has(LegendsRelic::Shard, 2));

    EnemyHit hit;
    hit.player = 0;
    hit.damage = 100000;
    bool dyingBeforeReward = false;
    for (s32 frame = 0; frame < 1800 && victories == 0; ++frame) {
        if (opponents.bosses().view().alive) {
            opponents.bosses().hurt(hit);
        }
        if (!opponents.bosses().view().alive && opponents.bosses().present()) {
            dyingBeforeReward = true;
            CHECK_FALSE(fixture.level->dreamcastBossCeremony().running());
        }
        tick();
    }
    CHECK(dyingBeforeReward);
    REQUIRE(victories == 1);
    CHECK_FALSE(opponents.bosses().present());
    CHECK(fixture.level->dreamcastBossCeremony().stage() ==
          LegendsDreamcastBossCeremony::Stage::Waiting);
    CHECK_FALSE(fixture.level->destination());
    CHECK(players[0]
              .actor.save()
              .progress()
              .legendsProgress(LegendsPlatform::Dreamcast)
              .has(LegendsRelic::Shard, 2));
    CHECK(players[0].actor.save().progress().legendsProgress(LegendsPlatform::N64).shards == 0x40);
    for (s32 frame = 0; frame < 60 * 60 && !fixture.level->destination(); ++frame) {
        tick();
    }
    REQUIRE(fixture.level->destination());
    CHECK(*fixture.level->destination() == "levelt1");
    CHECK(victories == 1);
    CHECK(fixture.level->dreamcastBossCeremony().finished());
    party[0].save = players[0].actor.save();
    fixture.level->completeTravel(party);
    CHECK(party[0]
              .save.progress()
              .legendsProgress(LegendsPlatform::Dreamcast)
              .hasCompleted("levelb6"));
    opponents.close();
    audio.close();
}

TEST_CASE("Dreamcast boss keys rise at the key spot through the scene's own opponent host, however "
          "far the boss backed away as it died",
          "[legends][dreamcast-boss-completion][dreamcast-boss-integration][assets]") {
    BossFixture fixture{"levela5"};
    const auto common = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    REQUIRE_FALSE(fixture.map.starts.empty());
    CharacterSave save;
    save.name = "KEY";
    save.progress().health = 9000;
    const std::array party{PartyMember{0, save}};
    fixture.level->initializeParty(party);
    LegendsTraversal traversal;
    traversal.open(fixture.map, 0, save);
    const auto& start = fixture.map.starts.front();
    LevelWorld world;
    LevelRef ref;
    ref.realmId = -1;
    ref.name = "dreamcast:levela5";
    REQUIRE(world.loadImported(
        fixture.device, common, ref,
        WorldLayout::fromDecoded({}, {{.kind = LocatorKind::Start, .position = start.position}},
                                 fixture.map.minBounds, fixture.map.maxBounds),
        traversal.collision(), fixture.level));
    const AssetLocator assets{common};
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
    GameServices services;
    services.config = &config;
    services.strings = &strings;
    services.assets = &assets;
    services.unpackedRoot = common;
    PlayOptions options;
    options.welcome = false;
    PlayScene play;
    REQUIRE(play.open(fixture.device, services, world, party, options));
    for (s32 tick = 0; tick < 900 && play.spawning(); ++tick) {
        REQUIRE(play.update(kStep, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(play.spawning());
    play.setCheats(0, {.god = true});
    const auto& bosses = play.bosses();
    test::OpponentsSeam(play).wakeBoss();
    EnemyHit lethal;
    lethal.player = 0;
    lethal.damage = 100000;
    test::OpponentsSeam(play).hurtBoss(lethal);
    REQUIRE(bosses.fighter().dying());
    REQUIRE(bosses.keySpot());
    const Vec3 key = *bosses.keySpot();
    Vec3 fell = *bosses.position();
    for (s32 tick = 0; tick < 60 * 30 && bosses.present(); ++tick) {
        fell = *bosses.position();
        REQUIRE(play.update(kStep, {}) == PlayOutcome::Running);
    }
    REQUIRE_FALSE(bosses.present());

    const auto& rewards = fixture.level->dreamcastBossVisit().rewards();
    std::optional<Vec3> rose;
    for (usize i = 0; i < rewards.count(); ++i) {
        if (rewards.effect(i).name == "BOSSKEY") {
            rose = rewards.effect(i).position;
        }
    }
    REQUIRE(rose);
    CHECK(*rose == key);
    CHECK(glm::distance(Vec2{fell.x, fell.z}, Vec2{key.x, key.z}) > 10);
}

TEST_CASE("Dreamcast E2 entrance cues move the native floor through the real opponent route",
          "[legends][dc-boss-entrance][dreamcast-boss-integration][assets]") {
    BossFixture fixture{"levele2"};
    const auto common = test::assetOrSkip("CRITTER").parent_path();
    const auto* const boss = fixture.level->importedBoss();
    REQUIRE(boss);
    CharacterSave save;
    save.name = "FLOOR";
    save.progress().health = 9000;
    std::array<PartyMember, 1> party;
    party[0].player = 0;
    party[0].save = save;
    fixture.level->initializeParty(party);
    LegendsTraversal traversal;
    traversal.open(fixture.map, 0, save);
    LevelWorld world;
    LevelRef ref;
    ref.realmId = -1;
    ref.name = "dreamcast:levele2";
    REQUIRE(world.loadImported(
        fixture.device, common, ref,
        WorldLayout::fromDecoded({}, {}, fixture.map.minBounds, fixture.map.maxBounds),
        traversal.collision(), fixture.level));
    ItemArchive weapons;
    REQUIRE(weapons.load(common / "WEAPONS"));
    EffectTrees effects;
    LevelSoundscape audio;
    audio.open(common, nullptr, nullptr);
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, save, nullptr, {.5f, -9.75f, 31}, 0);
    LevelOpponents opponents;
    opponents.open({fixture.device, world, weapons, effects, audio, common}, players);
    REQUIRE(opponents.bosses().present());
    REQUIRE_FALSE(opponents.bosses().view().awake);

    std::vector<std::pair<s32, Vec3>> floors;
    for (s32 index = 21; index <= 44; ++index) {
        if (index == 36 || index == 37) {
            continue;
        }
        const s32 id = LegendsSceneAdapter::kFixtureObjectBase + index;
        const auto object = fixture.level->adapter().fixtureObject(id);
        REQUIRE(object);
        REQUIRE(object->visible);
        floors.emplace_back(id, object->position);
    }
    REQUIRE(floors.size() == 22);
    test::OpponentScript events;
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    events.destroyedGenerator = [](s32) {};
    events.shake = [] {};
    events.help = [](s32, usize) { return false; };
    events.fallen = [](const Vec3&) {};
    test::ScriptedOpponents host{events};
    const std::array subjects{
        CameraSubject{players[0].actor.position(), players[0].actor.followPoint(), 3}};
    fixture.level->resetCamera(subjects);
    bool changed = false;
    for (s32 frame = 0; frame < 1800 && !changed; ++frame) {
        fixture.level->capturePresentation();
        fixture.level->followCamera(subjects, kStep);
        fixture.level->update(kStep, false);
        opponents.update(1, kStep, players, {}, host, host, host);
        usize moved = 0;
        for (const auto& [id, start] : floors) {
            const auto object = fixture.level->adapter().fixtureObject(id);
            REQUIRE(object);
            if (!opponents.bosses().view().awake) {
                CHECK(object->position == start);
            }
            moved += static_cast<usize>(object->position.y > start.y + .01f);
        }
        changed = moved == floors.size();
    }
    REQUIRE(opponents.bosses().view().awake);
    CHECK(changed);

    CHECK(opponents.bosses().fighter().moveName() == "START");
}

TEST_CASE("Dreamcast Skorne arenas keep the live player in view through entrance and startup",
          "[legends][dreamcast-camera][dreamcast-boss-integration][assets]") {
    const auto common = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    for (const auto* name : {"levele2", "levelf2"}) {
        CAPTURE(name);
        BossFixture fixture{name};
        REQUIRE_FALSE(fixture.map.starts.empty());
        CharacterSave save;
        save.name = "CAMERA";
        save.progress().health = 9000;
        const std::array party{PartyMember{0, save}};
        fixture.level->initializeParty(party);
        LegendsTraversal traversal;
        traversal.open(fixture.map, 0, save);
        const auto& start = fixture.map.starts.front();
        LevelWorld world;
        LevelRef ref;
        ref.realmId = -1;
        ref.name = std::string{"dreamcast:"} + name;
        REQUIRE(world.loadImported(
            fixture.device, common, ref,
            WorldLayout::fromDecoded({}, {{.kind = LocatorKind::Start, .position = start.position}},
                                     fixture.map.minBounds, fixture.map.maxBounds),
            traversal.collision(), fixture.level));
        const AssetLocator assets{common};
        const GameConfig config;
        StringTable strings;
        REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
        GameServices services;
        services.config = &config;
        services.strings = &strings;
        services.assets = &assets;
        services.unpackedRoot = common;
        PlayOptions options;
        options.welcome = false;
        PlayScene play;
        REQUIRE(play.open(fixture.device, services, world, party, options));
        bool entered = false;
        s32 awakeFrames = 0;
        const auto checkPlayer = [&] {
            REQUIRE(play.actor(0));
            const Vec3 position = play.actor(0)->position();
            const auto camera = play.viewCamera();
            const Vec4 clip =
                WorldCamera::projection(kPi / 3, 640.0f / 416) * camera.view() * Vec4{position, 1};
            CAPTURE(position.x, position.y, position.z, camera.position.x, camera.position.y,
                    camera.position.z, clip.x, clip.y, clip.w);
            REQUIRE(clip.w > 0);
            CHECK(std::abs(clip.x / clip.w) < 1);
            CHECK(std::abs(clip.y / clip.w) < 1);
        };
        for (s32 tick = 0; tick < 1800 && awakeFrames < 360; ++tick) {
            REQUIRE(play.update(kStep, {}) == PlayOutcome::Running);
            if (!entered && fixture.level->opponentsReady()) {
                entered = true;
            }
            if (entered) {
                CAPTURE(tick, awakeFrames, play.bosses().fighter().moveName());
                checkPlayer();
            }
            if (play.bosses().view().awake) {
                ++awakeFrames;
            }
        }
        REQUIRE(entered);
        REQUIRE(awakeFrames == 360);
        checkPlayer();
    }
}

TEST_CASE("Dreamcast victory speech reaches the mixer once and survives an offline pause",
          "[legends][dreamcast-boss-completion][dreamcast-sounds][assets]") {
    const auto native = nativeRootOrSkip();
    if (!std::filesystem::is_regular_file(native.parent_path() / "disc/AUDIO/AUD_DATA.ROM")) {
        SKIP("Dreamcast speech banks are not installed");
    }
    AudioMixer mixer{48000};
    AudioMixer referenceMixer{48000};
    SoundPlayer output{mixer};
    SoundPlayer reference{referenceMixer};
    LegendsDreamcastSounds bank;
    REQUIRE(bank.open(native));
    std::vector<SoundPlayer::Event> referenceEvents;
    const SoundPlayer::Capture referenceCapture{
        &reference, [&](const SoundPlayer::Event& event) { referenceEvents.push_back(event); }};
    REQUIRE(bank.play(reference, 0x27000a) != kNoSound);
    REQUIRE(referenceEvents.size() == 1);
    const auto target = referenceEvents.front();
    REQUIRE(target.kind == SoundPlayer::Event::Kind::Play);
    CHECK(target.bank.starts_with("dreamcast/"));

    BossFixture fixture{"levelb6"};
    auto party = bossParty();
    fixture.level->initializeParty(party);
    const auto* boss = fixture.level->importedBoss();
    REQUIRE(boss);
    BossPlayers players{party, boss->position};
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    fixture.level->bindStrings(&strings);
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture capture{
        &output, [&](const SoundPlayer::Event& event) { events.push_back(event); }};
    const auto isDefeatVoice = [&](const SoundPlayer::Event& event) {
        return event.kind == SoundPlayer::Event::Kind::Play && event.bank == target.bank &&
               event.call == target.call;
    };
    const auto defeatVoices = [&] { return std::ranges::count_if(events, isDefeatVoice); };
    std::array<f32, 1600> samples{};
    const auto serviceAudio = [&] {
        fixture.level->playSounds(output, players.standing.front()->position());
        output.update();
        mixer.mix(samples);
    };
    fixture.level->bossDefeated(boss->position, players.standing);
    for (s32 tick = 0; tick < 1800 && defeatVoices() == 0; ++tick) {
        fixture.step(players.standing);
        serviceAudio();
    }
    REQUIRE(defeatVoices() == 1);
    const auto event = std::ranges::find_if(events, isDefeatVoice);
    REQUIRE(event != events.end());
    const SoundHandle voice = event->handle;
    REQUIRE(output.isPlaying(voice));
    const auto stage = fixture.level->dreamcastBossCeremony().stage();
    const s32 wait = fixture.level->dreamcastBossCeremony().ticksLeft();
    const auto caption = fixture.level->dreamcastBossCeremony().caption();
    REQUIRE(caption);
    fixture.level->pauseSounds();
    output.setCategoryPaused(SoundCategory::Effects, true);
    for (s32 tick = 0; tick < 180; ++tick) {

        fixture.level->update(0, false);
        serviceAudio();
        CHECK(std::ranges::all_of(samples, [](f32 sample) { return sample == 0; }));
    }
    CHECK(output.isPlaying(voice));
    CHECK(defeatVoices() == 1);
    CHECK(fixture.level->dreamcastBossCeremony().stage() == stage);
    CHECK(fixture.level->dreamcastBossCeremony().ticksLeft() == wait);
    REQUIRE(fixture.level->dreamcastBossCeremony().caption());
    CHECK(fixture.level->dreamcastBossCeremony().caption()->shown == caption->shown);
    CHECK(fixture.level->dreamcastBossCeremony().caption()->page == caption->page);
    CHECK(fixture.level->dreamcastBossCeremony().caption()->group == caption->group);
    output.setCategoryPaused(SoundCategory::Effects, false);
    f64 energy = 0;
    for (s32 tick = 0; tick < 60 * 180 && !fixture.level->destination(); ++tick) {
        fixture.step(players.standing);
        serviceAudio();
        for (const f32 sample : samples) {
            energy += static_cast<f64>(sample) * sample;
        }
    }
    CHECK(energy > .001);
    CHECK(defeatVoices() == 1);
    REQUIRE(fixture.level->destination());
    CHECK(*fixture.level->destination() == "levelt1");
    CHECK_FALSE(output.isPlaying(voice));

    for (const u32 call : {0x0aU, 0x0bU, 0x0fU}) {
        CHECK(std::ranges::count_if(events, [&](const SoundPlayer::Event& value) {
                  return value.kind == SoundPlayer::Event::Kind::Play &&
                         value.bank == target.bank && value.call == call;
              }) == 1);
    }
    fixture.level->stopSounds();
    reference.stopAll();
}
