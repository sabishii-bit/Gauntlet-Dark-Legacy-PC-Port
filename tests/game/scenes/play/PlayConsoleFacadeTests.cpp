#include <array>
#include <filesystem>
#include <limits>
#include <type_traits>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/assets/WorldData.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/world/SampleLevel.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeSoundBank.h"
#include "game/console/NoclipMotion.h"
#include "game/context/GameServices.h"
#include "game/level/LevelCatalog.h"
#include "game/level/SpawnedObjects.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE(
    "Flight discards nonfinite input and caps a diagonal wish at the same speed as a straight one",
    "[play-parts]") {
    test::PlayFixture stage;
    PlayConsoleFacade subject{stage.audio, stage.session, stage.party, stage.combat};

    stage.session.markOpen();
    stage.add(2);
    stage.add(0);
    stage.combat.setCheats(2, {.noclip = true});
    SessionInputs::Frame frame{};
    frame[2].consoleFlight = {3, 4, 0};
    frame[0].consoleFlight = {1, 0, 0};
    subject.advanceConsoleFlight(0.25, frame);
    const auto spot = stage.party.members().front().actor.position();
    CHECK(glm::length(spot) == Catch::Approx(NoclipMotion::kSpeed * 0.25f));
    CHECK(stage.party.members().back().actor.position() == Vec3(0));
    frame[2].consoleFlight.x = std::numeric_limits<f32>::infinity();
    subject.advanceConsoleFlight(0.25, frame);
    CHECK(stage.party.members().front().actor.position() == spot);
}

TEST_CASE("Switch, gate and chest changes need a writable console and an open level",
          "[play-parts]") {
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::pressSwitch),
                                           const PlayConsoleFacade&, usize>);
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::unlockGate),
                                           const PlayConsoleFacade&, usize>);
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::lockGate),
                                           const PlayConsoleFacade&, usize>);
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::setChestLocked),
                                           const PlayConsoleFacade&, usize, bool>);
    test::PlayFixture stage;
    CHECK_FALSE(stage.console.pressSwitch(0));
    CHECK_FALSE(stage.console.unlockGate(0));
    CHECK_FALSE(stage.console.lockGate(0));
    CHECK_FALSE(stage.console.setChestLocked(0, true));
}

TEST_CASE("The console keeps another level's data and layout until its archives are released",
          "[play-parts][lent-level]") {
    LevelRef lent;
    lent.realm = "TOWN";
    lent.name = "G1";
    lent.directory = "LEVELS/LEVELG1";
    const auto root = test::scratchDirectory("console-lent-level");
    std::filesystem::create_directories(root / "wdata");
    std::filesystem::create_directories(root / lent.directory);
    writeTextFile(root / lent.worldDataFile(), R"({"levels":[{"name":"G1"}]})");
    writeTextFile(root / lent.directory / "world.json",
                  R"({"objects":[{"name":"WALL","position":[0,0,0]}],"locators":[]})");
    const GameServices services{.unpackedRoot = root};
    test::PlayFixture stage;
    stage.session.bindServices(services);
    const WorldData* data = stage.console.borrowData(lent);
    const WorldLayout* layout = stage.console.borrowLayout(lent);
    REQUIRE(data != nullptr);
    REQUIRE(layout != nullptr);

    std::filesystem::remove_all(root);

    CHECK(stage.console.borrowData(lent) == data);
    CHECK(stage.console.borrowLayout(lent) == layout);
    stage.console.releaseArchives();
    CHECK(stage.console.borrowData(lent) == nullptr);
    CHECK(stage.console.borrowLayout(lent) == nullptr);
}

TEST_CASE("An object that is loaded ahead waits unplaced until the console stands it",
          "[play-parts][spawned-objects-warm]") {
    const GameServices services{.unpackedRoot = test::sampleLevel("console-facade-warm")};
    LevelRef lent;
    lent.name = "TEST";
    test::PlayFixture stage;
    stage.session.bindServices(services);
    using WarmOutcome = SpawnedObjects::WarmOutcome;
    CHECK(stage.console.warmObject(lent, "WALL") == WarmOutcome::LoadFailed);
    CHECK(stage.console.objects().sourceCount() == 0);

    test::FakeRenderDevice device;
    stage.console.connectLevel(&stage.world, &device);
    CHECK(stage.console.warmObject(lent, "NOTHING_OF_THE_KIND") == WarmOutcome::NoName);
    REQUIRE(stage.console.warmObject(lent, "WALL") == WarmOutcome::Ready);
    CHECK(stage.console.objects().count() == 0);
    CHECK(stage.console.objects().bindingCount() == 1);
    CHECK(stage.console.consoleSpawns() == 0);
    const auto textures = device.texturesCreated;
    REQUIRE(stage.console.spawnObject(lent, "WALL", {1, 2, 3}, 0));
    CHECK(stage.console.objects().count() == 1);
    CHECK(device.texturesCreated == textures);
    stage.console.clearObjects();
}

TEST_CASE("The console finds the level's own pickup records by their exact name",
          "[play-parts][item-record]") {
    const auto root = test::SyntheticStageBuilder("console-item-record").everything().root();
    const LevelRef level = test::SyntheticStageBuilder::levelRef();
    writeTextFile(root / level.directory / "world.json", R"({
      "objects":[{"name":"FLOOR","position":[0,0,0],"next":-1,"flags":4}],
      "itemInfos":[{"type":3,"name":"HUT","radius":1,"height":1},
                   {"type":1,"name":"BELL","radius":1,"height":1}],
      "bounds":{"min":[-400,-10,-400],"max":[400,50,400]}})");
    test::PlayFixture stage;
    CHECK_FALSE(stage.console.hasItemRecord("BELL"));
    test::FakeRenderDevice device;
    REQUIRE(stage.world.load(device, root, level));
    CHECK(stage.console.hasItemRecord("BELL"));
    CHECK_FALSE(stage.console.hasItemRecord("bell"));
    CHECK_FALSE(stage.console.hasItemRecord("HUT"));
    CHECK_FALSE(stage.console.hasItemRecord(""));
    stage.console.connectLevel(nullptr, &device);
    CHECK_FALSE(stage.console.hasItemRecord("BELL"));
}

TEST_CASE(
    "Another level's voices that are loaded ahead stay unheard until the console borrows them",
    "[play-parts][soundscape-warm]") {
    const auto root = test::scratchDirectory("console-warm-voices");
    const std::array<test::NativeSoundSample, 1> samples{{{48000, {0, 0, 0, 0}}}};
    test::writeNativeSoundBank(root / "audio/LENT",
                               R"({"sounds":[{"index":0,"name":"S_LENT","id":0,"duration":-1,
        "volume":127,"duck":0,"priority":0,
        "sequence":[{"sample":0,"loopStart":false,"loopBack":false}]}]})",
                               samples);
    const GameServices services{.unpackedRoot = root};
    test::PlayFixture stage;
    stage.session.bindServices(services);
    const LevelAudioInfo voices{.bank = "LENT", .stream = {}};
    const LevelAudioInfo silent{.bank = "", .stream = "MUSIC"};
    const LevelAudioInfo absent{.bank = "ABSENT", .stream = {}};
    CHECK_FALSE(stage.console.warmOpponentSounds(nullptr));
    CHECK_FALSE(stage.console.warmOpponentSounds(&silent));
    CHECK_FALSE(stage.console.warmOpponentSounds(&absent));
    REQUIRE(stage.console.warmOpponentSounds(&voices));
    CHECK_FALSE(stage.audio.hasNamed("S_LENT"));

    std::filesystem::remove_all(root / "audio");
    REQUIRE(stage.console.borrowOpponentSounds({}, &voices));
    CHECK(stage.audio.hasNamed("S_LENT"));
}
}
