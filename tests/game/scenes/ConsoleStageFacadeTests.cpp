#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/shared/app/LegendsGateways.h"
#include "fixtures/NativeSoundBank.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/level/LevelCatalog.h"
#include "game/online/ExpansionStages.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr f64 kStep = 1.0 / 60.0;
constexpr s32 kSeats = 2;

/** A level open for two seats (the tower for "L1"), stepped a tick at a time as every peer
 * steps it, with one seat's console line in a tick of its own. */
struct Fixture {
    std::filesystem::path root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    GameConfig config;
    LevelCatalog catalog;
    StringTable strings;
    f32 stopTimeTotal = 0;
    LevelWorld world;
    GameServices context;
    PlayScene scene;
    u64 tick = 0;

    explicit Fixture(std::string_view levelName, TowerGateways* gateways = nullptr) {
        test::assetOrSkip(std::format("LEVELS/LEVEL{}/WORLDS.PS2", levelName));
        config.timing.tickRate = 60;
        REQUIRE(catalog.load(root));
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        const auto level =
            levelName == "L1" ? std::optional{LevelRef::tower()} : catalog.byName(levelName);
        REQUIRE(level);
        REQUIRE(world.load(device, root, *level));
        context.config = &config;
        context.levels = &catalog;
        context.strings = &strings;
        context.unpackedRoot = root;
        std::vector<PartyMember> party;
        for (s32 seat = 0; seat < kSeats; ++seat) {
            CharacterSave save;
            save.name = "TESTER";
            save.character = seat;
            save.color = seat;
            party.push_back({seat, save, static_cast<usize>(seat), false, 100});
        }
        PlayOptions options;
        options.welcome = false;
        REQUIRE(scene.open(device, context, world, party, options,
                           {.stopTimeTotal = &stopTimeTotal, .gateways = gateways}));
    }

    /** One tick carrying `line` for `seat`; what the scene answers it. */
    PlayScene::RecordedStep say(std::string line, u8 seat) {
        const std::array actions{ConsoleAction{seat, std::move(line)}};
        auto step = scene.recordStep(1, ++tick, kStep, {}, actions);
        REQUIRE(step.consoleReplies.size() == 1);
        return step;
    }
};

} // namespace

TEST_CASE("console travel names the place, whether it is a challenge, and the way back",
          "[native-console][assets]") {
    auto fixture = std::make_unique<Fixture>("G2");
    auto& scene = fixture->scene;
    PlayScene::LocalSnapshot opened;
    REQUIRE(scene.saveLocal(opened));

    // Into a challenge, the way back is where the one who asked stood.
    const auto s1 = fixture->catalog.byName("S1");
    REQUIRE(s1);
    const Vec3 asked = scene.actor(1)->position();
    const Vec3 beside = scene.actor(0)->position();
    REQUIRE((asked.x != beside.x || asked.z != beside.z));
    const auto challenge = fixture->say("goto S1", 1);
    CHECK(challenge.outcome == PlayOutcome::Travel);
    CHECK(scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{*s1, std::nullopt, std::nullopt});
    CHECK(scene.destination() == *s1);
    CHECK(scene.secretTravel());
    scene.resumeFromChallenge(scene.party());
    CHECK(scene.actor(0)->position().x == Catch::Approx(asked.x));
    CHECK(scene.actor(0)->position().z == Catch::Approx(asked.z));

    // A level and a point there: no challenge.
    REQUIRE(scene.restoreLocal(opened));
    const auto g1 = fixture->catalog.byName("G1");
    REQUIRE(g1);
    const auto level = fixture->say("goto G1 4 5 6", 1);
    CHECK(level.outcome == PlayOutcome::Travel);
    CHECK(scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{*g1, Vec3{4, 5, 6}, std::nullopt});
    CHECK(scene.destination() == *g1);
    CHECK_FALSE(scene.secretTravel());

    // unlock_tower in the tower reopens it where the one who asked stands, facing their way.
    fixture.reset();
    auto tower = std::make_unique<Fixture>("L1");
    const PlayerActor* owner = tower->scene.actor(1);
    REQUIRE(owner != nullptr);
    const Vec3 at = owner->position();
    const f32 yaw = owner->yaw();
    const auto reopened = tower->say("unlock_tower", 1);
    CHECK(reopened.outcome == PlayOutcome::Travel);
    CHECK(tower->scene.consoleTravelRequest() ==
          PlayScene::ConsoleTravelRequest{LevelRef::tower(), at, yaw});
    CHECK(tower->scene.destination() == LevelRef::tower());
    CHECK_FALSE(tower->scene.secretTravel());
}

TEST_CASE("shared Legends travel replays the same destination using the room's worlds",
          "[native-console][online-console][assets]") {
    ExpansionStages worlds;
    worlds.configure(1);
    auto fixture = std::make_unique<Fixture>("G2", &worlds);
    auto& scene = fixture->scene;
    for (const auto* line : {"goto DC levelt1", "goto levelb1", "goto dc mount1",
                             "goto n64 mount1 preview", "goto n64 ../mount1", "goto back"}) {
        CAPTURE(line);
        CHECK(fixture->say(line, 1).outcome == PlayOutcome::Running);
        CHECK_FALSE(scene.consoleTravelRequest());
    }
    PlayScene::LocalSnapshot opened;
    REQUIRE(scene.saveLocal(opened));
    const auto mountain = worlds.resolveMap("mount1", std::nullopt);
    REQUIRE(mountain);
    CHECK(fixture->say("goto N64 MOUNT1", 1).outcome == PlayOutcome::Travel);
    CHECK(scene.destination() == *mountain);
    CHECK(ExpansionStages::destination(scene, 1) == mountain);
    CHECK_FALSE(ExpansionStages::destination(scene, 2));
    const auto first = scene.nativeAgreementDigest();
    REQUIRE(first);
    REQUIRE(scene.restoreLocal(opened));
    CHECK(fixture->say("goto mount1", 1).outcome == PlayOutcome::Travel);
    CHECK(scene.nativeAgreementDigest() == first);
    REQUIRE(scene.restoreLocal(opened));
    worlds.configure(2);
    CHECK(fixture->say("goto dC LEVELt1", 0).outcome == PlayOutcome::Travel);
    CHECK(scene.destination().name == "levelt1");
    CHECK(scene.destination().realm == "Dreamcast");
    CHECK(ExpansionStages::isTower(scene.destination()));
}

TEST_CASE("Legends towers leave Dark Legacy progress alone and return home before challenges",
          "[native-console][online-console][assets]") {
    ExpansionStages worlds;
    auto fixture = std::make_unique<Fixture>("G2");
    const auto installed = ExpansionStages::mask(
        legendsGatewayWorlds(fixture->root, {}, std::filesystem::current_path(), true));
    if (installed == 0) {
        SKIP("Requires at least one Legends campaign");
    }
    worlds.configure(installed);
    const auto tower =
        worlds.resolveMap((installed & 1U) != 0 ? "tower2" : "levelt1", std::nullopt);
    REQUIRE(tower);
    auto& scene = fixture->scene;
    auto party = scene.party();
    scene.close();
    PlayOptions options;
    REQUIRE(
        worlds.load(fixture->device, fixture->root, *tower, party, fixture->world, options, {}));
    REQUIRE(scene.open(fixture->device, fixture->context, fixture->world, party, options,
                       {.stopTimeTotal = &fixture->stopTimeTotal, .gateways = &worlds}));
    REQUIRE(scene.liveSave(1));
    const auto unlocked = scene.liveSave(1)->progress().unlocked;
    for (const auto* line : {"goto S4", "goto S1 4 5 6", "unlock_tower", "suicide"}) {
        CAPTURE(line);
        const auto step = fixture->say(line, 1);
        CHECK(step.outcome == PlayOutcome::Running);
        CHECK_FALSE(scene.consoleTravelRequest());
        CHECK_FALSE(scene.roster().fallen(1));
        CHECK(scene.liveSave(1)->progress().unlocked == unlocked);
        CHECK_FALSE(step.consoleReplies.front().text.empty());
    }
    CHECK(fixture->say("goto back", 1).outcome == PlayOutcome::Travel);
    CHECK(scene.destination() == LevelRef::tower());
}

TEST_CASE("The console stage spawns through named operations that need a loaded kind",
          "[console-stage]") {
    test::PlayFixture parts;
    ConsoleStageFacade stage(parts.session, parts.party, parts.combat, parts.console, parts.cameras,
                             parts.encounter, parts.travel, PlayOutputFacade::ConsolePlay::Offline);
    CHECK_FALSE(stage.loadEnemyKind(kGruntKind));
    CHECK_FALSE(stage.spawnEnemy({.kind = kGruntKind, .placed = true}, {}).has_value());
    CHECK(parts.combat.opponents().enemies().count() == 0);
}

TEST_CASE("A later console stage borrows another level's voices and layout without its files",
          "[console-stage][lent-level]") {
    LevelRef lent;
    lent.realm = "TOWN";
    lent.name = "G1";
    lent.directory = "LEVELS/LEVELG1";
    const auto root = test::scratchDirectory("console-stage-lent-level");
    std::filesystem::create_directories(root / "wdata");
    std::filesystem::create_directories(root / lent.directory);
    writeTextFile(root / lent.worldDataFile(),
                  R"({"levels":[{"name":"G1","audioIndex":0}],"audio":[{"bank":"LENT"}]})");
    writeTextFile(root / lent.directory / "world.json",
                  R"({"objects":[{"name":"WALL","position":[0,0,0]}],"locators":[]})");
    const std::array<test::NativeSoundSample, 1> samples{{{48000, {0, 0, 0, 0}}}};
    test::writeNativeSoundBank(root / "audio" / "LENT",
                               R"({"sounds":[{"index":0,"name":"S_LENT","id":0,"duration":-1,
        "volume":127,"duck":0,"priority":0,
        "sequence":[{"sample":0,"loopStart":false,"loopBack":false}]}]})",
                               samples);
    const GameServices services{.unpackedRoot = root};
    test::PlayFixture parts;
    parts.session.bindServices(services);
    const auto stageOfOneLine = [&parts] {
        return ConsoleStageFacade(parts.session, parts.party, parts.combat, parts.console,
                                  parts.cameras, parts.encounter, parts.travel,
                                  PlayOutputFacade::ConsolePlay::Shared);
    };
    const WorldLayout* layout = stageOfOneLine().borrowLayout(lent);
    REQUIRE(layout != nullptr);
    REQUIRE(stageOfOneLine().borrowVoices(lent));

    std::filesystem::remove_all(root);

    CHECK(stageOfOneLine().borrowLayout(lent) == layout);
    CHECK(stageOfOneLine().borrowVoices(lent));
}
