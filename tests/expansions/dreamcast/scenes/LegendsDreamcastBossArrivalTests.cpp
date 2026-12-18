#include <algorithm>
#include <cmath>

#include "engine/audio/AudioMixer.h"
#include "engine/io/AssetLocator.h"

#include "LegendsDreamcastBossCompletionFixture.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/config/GameConfig.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCameraFacade.h"

TEST_CASE("Absent Dreamcast speech and wizard resources cannot strand boss completion",
          "[legends][dreamcast-boss-completion][dreamcast-sounds]") {
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    LegendsDreamcastSounds missing;
    REQUIRE_FALSE(missing.open(test::scratchDirectory("dc-victory-no-audio") / "native"));
    LegendsDreamcastBossVisit visit;
    const std::array players{Vec3{3, 0, 10}};
    REQUIRE(visit.begin(26, 2, 0, 4, Vec3{0}, players));
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture capture{
        &output, [&](const SoundPlayer::Event& event) { events.push_back(event); }};
    std::array<f32, 1600> samples{};
    for (s32 tick = 0; tick < 60 * 60 && !visit.state().finished(); ++tick) {
        visit.update(kStep);
        visit.playSounds(output, missing);
        output.update();
        mixer.mix(samples);
    }
    CHECK(visit.state().finished());
    CHECK(events.empty());
    CHECK(output.voiceCount() == 0);
    CHECK(std::ranges::all_of(samples, [](f32 sample) { return sample == 0; }));
    visit.stopSounds();
}

TEST_CASE("Dreamcast Chimera follows the actual A5 elevator before awakening",
          "[legends][dc-boss-ai][dc-boss-elevator][dreamcast-boss-integration][assets]") {
    BossFixture fixture{"levela5"};
    const auto common = test::assetOrSkip("CRITTER").parent_path();
    const auto* const encounter = fixture.level->importedBoss();
    REQUIRE(encounter);
    const auto* motion = fixture.level->adapter().dreamcastWorldMotion();
    REQUIRE(motion);
    const auto pad = std::ranges::find(motion->switches(), 8U,
                                       &LegendsDreamcastWorldMotion::Switch::nativeIndex);
    REQUIRE(pad != motion->switches().end());
    REQUIRE(pad->target == 15);
    CharacterSave save;
    save.name = "RIDER";
    LegendsTraversal traversal;
    traversal.open(fixture.map, 0, save);
    LevelWorld world;
    LevelRef ref;
    ref.realmId = -1;
    ref.name = "dreamcast:levela5";
    REQUIRE(world.loadImported(
        fixture.device, common, ref,
        WorldLayout::fromDecoded({}, {}, fixture.map.minBounds, fixture.map.maxBounds),
        traversal.collision(), fixture.level));
    Bosses bosses;
    bosses.open(fixture.device, common, &world.collision(), {}, 'A');
    REQUIRE(bosses.preload(encounter->kind, fixture.level->loadBossAssets(fixture.device, common)));
    REQUIRE(bosses.spawn(encounter->kind, encounter->position, encounter->yaw));
    const auto initial = world.collision().floorAt(bosses.fighter().position(), 4, 1000);
    REQUIRE(initial);
    CHECK(initial->object >= 15);
    CHECK(initial->object <= 20);
    const Vec3 bossStart = bosses.fighter().position();
    REQUIRE((bosses.fighter().data()->typeFlags() & 0x80U) != 0);
    const std::array closePlayer{EnemyView{.player = 0, .position = bossStart + Vec3{0, 0, 10}}};

    for (s32 tick = 0; tick < 180; ++tick) {
        world.update(kStep, false);
        CHECK_FALSE(fixture.level->bossActivationReady(bosses.fighter().position()));
        bosses.update(1, kStep, closePlayer,
                      fixture.level->bossActivationReady(bosses.fighter().position()));
        CHECK_FALSE(bosses.view().awake);
    }

    Vec3 standing = motion->switchPosition(static_cast<usize>(pad - motion->switches().begin()));
    const auto padFloor = world.collision().floorAt(standing, 4, 1000);
    REQUIRE(padFloor);
    standing.y = padFloor->y;
    PlayerActor visitor;
    visitor.spawn(0, save, nullptr, standing, 0);
    std::array visitors{&visitor};
    fixture.level->updateParty(visitors, kStep, false);
    REQUIRE(pad->active);
    const std::array distantPlayer{EnemyView{.player = 0, .position = {0, 0, 500}}};
    bool descended = false;
    for (s32 tick = 0; tick < 360; ++tick) {
        world.update(kStep, false);
        const Vec3 expected{motion->riderTransform(initial->object) * Vec4{bossStart, 1}};
        if (tick == 0) {
            CHECK_FALSE(world.collision().solid(initial->object));
            CHECK(world.collision().solid(initial->object, 2));
            CHECK(fixture.level->bossActivationReady(bosses.fighter().position()));
        }
        bosses.update(1, kStep, distantPlayer,
                      fixture.level->bossActivationReady(bosses.fighter().position()));
        CAPTURE(tick, expected.y, bosses.fighter().position().y);
        CHECK_FALSE(bosses.view().awake);
        CHECK(std::abs(bosses.fighter().position().y - expected.y) < .002f);
        for (s32 child = 1; child <= static_cast<s32>(bosses.fighter().childCount()); ++child) {
            const auto* part = bosses.fighter().child(bosses.fighter().id() + child);
            REQUIRE(part);
            CHECK(std::abs(part->position().y - expected.y) < .002f);
        }
        descended |= expected.y < bossStart.y - 1;
    }
    CHECK(descended);
    CHECK(std::abs(bosses.fighter().position().y - (bossStart.y - 23)) < .002f);
    CHECK_FALSE(fixture.level->bossActivationReady(bosses.fighter().position()));

    const std::array arrived{
        EnemyView{.player = 0, .position = bosses.fighter().position() + Vec3{0, 0, 10}}};
    bosses.update(1, kStep, arrived, false);
    CHECK(bosses.view().awake);
}

TEST_CASE("Dreamcast Chimera entrance cannot pre-arm the platform activation deadline",
          "[legends][dc-boss-ai][dc-boss-elevator][dc-boss-entrance-arm][assets]") {
    BossFixture fixture{"levela5"};
    const auto common = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    REQUIRE_FALSE(fixture.map.starts.empty());
    CharacterSave save;
    save.name = "RIDER";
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
    REQUIRE(play.spawning());
    for (s32 tick = 0; tick < 900 && play.spawning(); ++tick) {
        REQUIRE(play.update(kStep, {}) == PlayOutcome::Running);
        CHECK_FALSE(play.bosses().view().awake);
    }
    REQUIRE_FALSE(play.spawning());
    REQUIRE(play.bosses().position());
    const Vec3 boss = *play.bosses().position();

    REQUIRE(play.relocate(boss + Vec3{0, 0, 10}));
    for (s32 tick = 0; tick < 180; ++tick) {
        REQUIRE(play.update(kStep, {}) == PlayOutcome::Running);
        CHECK_FALSE(fixture.level->bossActivationReady(*play.bosses().position()));
        CHECK_FALSE(play.bosses().view().awake);
        CHECK_FALSE(play.cameras().bossSubject().engaged);
    }

    const auto* motion = fixture.level->adapter().dreamcastWorldMotion();
    REQUIRE(motion);
    const auto pad = std::ranges::find(motion->switches(), 8U,
                                       &LegendsDreamcastWorldMotion::Switch::nativeIndex);
    REQUIRE(pad != motion->switches().end());
    REQUIRE_FALSE(pad->active);
    Vec3 switchPoint = motion->switchPosition(static_cast<usize>(pad - motion->switches().begin()));
    const auto floor = world.collision().floorAt(switchPoint, 4, 1000);
    REQUIRE(floor);
    switchPoint.y = floor->y;
    REQUIRE(play.relocate(switchPoint));
    bool moving = false;

    s32 engaged = -1;
    s32 woke = -1;
    for (s32 tick = 0; tick < 600 && !play.bosses().view().awake; ++tick) {
        REQUIRE(play.update(kStep, {}) == PlayOutcome::Running);
        moving |= fixture.level->bossActivationReady(*play.bosses().position());
        if (engaged < 0 && play.cameras().bossSubject().engaged) {
            engaged = tick;
            CHECK_FALSE(play.bosses().view().awake);
        }
        if (play.bosses().view().awake) {
            woke = tick;
        }
    }
    CHECK(pad->active);
    CHECK(moving);
    CHECK(play.bosses().view().awake);
    CHECK(play.bosses().position()->y < boss.y - 1);
    REQUIRE(engaged >= 0);

    CHECK(woke - engaged >= 121);
}

TEST_CASE("Only the Underworld's Skorne, once fallen, is followed by the Dreamcast ending's movie",
          "[legends][dreamcast-boss-completion][dreamcast-movies][assets]") {
    const auto [arena, movies] =
        GENERATE(std::pair{"levelf2", usize{1}}, std::pair{"levele2", usize{0}},
                 std::pair{"levelb6", usize{0}});
    CAPTURE(arena);
    const BossFixture fixture{arena};
    CHECK_FALSE(fixture.level->isTower());
    auto party = bossParty();
    fixture.level->initializeParty(party);
    const auto* const boss = fixture.level->importedBoss();
    REQUIRE(boss);
    BossPlayers players{party, boss->position};
    CHECK(fixture.level->victoryMovies().empty());
    fixture.level->bossDefeated(boss->position, players.standing);
    const auto found = fixture.level->victoryMovies();
    REQUIRE(found.size() == movies);
    if (movies == 1) {
        CHECK(found[0].picture.filename() == "ENDWIN.M1V");
    }
}

TEST_CASE("The Dreamcast Tower says it is a tower, so it is quit from as one",
          "[legends][dreamcast-boss-completion][dreamcast-tower][assets]") {
    const BossFixture fixture{"levelt1"};
    CHECK(fixture.level->isTower());
}
