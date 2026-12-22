#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/shared/app/LegendsGateways.h"
#include "game/characters/Progression.h"
#include "game/online/ExpansionStages.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/online/NativeRoom.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/scenes/play/PlayDialogueMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;

void requireCampaign(u8 mask) {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const auto worlds = legendsGatewayWorlds(root, {}, std::filesystem::current_path(), true);
    if ((ExpansionStages::mask(worlds) & mask) != mask) {
        SKIP("Optional campaign not installed");
    }
}

struct ReleaseStage {
    test::FakeRenderDevice device;
    GameConfig config;
    LevelCatalog levels;
    StringTable strings;
    GameServices services;
    f32 stopTime = 0;
    StageOpeningBuilder builder;
    LevelWorld world;
    PlayScene scene;
    MatchContext match;
    NativeRollbackDriver driver;

    explicit ReleaseStage(std::string_view name) {
        const auto ref = ExpansionStages::resolve(name, {}, 3);
        REQUIRE(ref);
        const auto id = ExpansionStages::sceneId(*ref);
        REQUIRE(id);
        services.unpackedRoot = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
        REQUIRE(levels.load(services.unpackedRoot));
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        config.timing.tickRate = 60;
        services.config = &config;
        services.levels = &levels;
        services.strings = &strings;
        device.recordDraws = false;
        builder.bind(device, services, {.stopTimeTotal = &stopTime});
        builder.installExpansions(3);
        match.epoch = 5;
        match.scene = *id;
        match.inputLead = 0;
        match.owners = {1, 2, 0, 0};
        match.grants = {40, 41, 0, 0};
        std::array party{test::NativeRoom::member(0), test::NativeRoom::member(1)};
        party[1].player = 1;
        for (auto& member : party) {
            member.save.progress().health = 5000;
        }
        const auto opening = StageOpeningBuilder::Opening::capture(*ref, party, {}, {}, 0);
        REQUIRE(builder.build(opening, {1, 0}, world, scene));
        REQUIRE(scene.beginRecordedAudio(match.epoch));
        REQUIRE(driver.bind(scene, match, 1, NativeRollbackDriver::AudioMode::Required));
    }
    void remote(u64 tick, bool edge) {
        SessionInputs::Frame inputs;
        inputs[1].move = {{edge ? -1.0f : 1.0f, 0}, 0.75f};
        inputs[1].attack = inputs[1].attackPressed = edge;
        const auto command = SessionInputs::command(inputs[1], match.epoch, tick, 41, 1);
        REQUIRE(driver.submit(2, std::array{command}) == NativeRollbackDriver::Admission::Accepted);
    }
    NativeRollbackDriver::Result step(u64 tick) {
        const auto observed = driver.observePeerTick(2, match.epoch, tick);
        REQUIRE(observed == (tick == 1 ? NativeRollbackDriver::Admission::Duplicate
                                       : NativeRollbackDriver::Admission::Accepted));
        REQUIRE(driver.sample({}));
        auto result = driver.advance();
        REQUIRE(result.status == NativeRollbackDriver::Status::Advanced);
        return result;
    }
};

TEST_CASE("Legends corrects eight speculative ticks across a digest boundary",
          "[legends-rewind][assets]") {
    const auto name = GENERATE(as<std::string_view>{}, "mount1", "levelb1", "boss1", "levele2",
                               "tower2", "levelt1", "ice4", "levela6");
    CAPTURE(name);
    requireCampaign(name.starts_with("level") ? 2 : 1);
    auto baseline = std::make_unique<ReleaseStage>(name);
    auto delayed = std::make_unique<ReleaseStage>(name);
    PlayScene::LocalSnapshot point;
    REQUIRE(delayed->scene.saveLocal(point));
    REQUIRE(delayed->scene.canRestoreLocal(point));
    CHECK_FALSE(baseline->scene.canRestoreLocal(point));
    const auto initial = delayed->scene.nativeAgreementDigest();
    REQUIRE(initial);
    REQUIRE(delayed->scene.nativeLocalDigest(point) == initial);
    std::optional<NativeRollbackDriver::ConfirmedDigest> expected;
    constexpr u64 kMissing = 300;
    for (u64 tick = 1; tick < kMissing + RollbackInputs::kPredictionTicks; ++tick) {
        CAPTURE(tick);
        const bool edge = tick == kMissing;
        baseline->remote(tick, edge);
        if (!edge) {
            delayed->remote(tick, false);
        }
        const auto normal = baseline->step(tick);
        const auto late = delayed->step(tick);
        if (edge) {
            REQUIRE(normal.digests.size() == 1);
            expected = normal.digests.front();
        }
        if (tick >= kMissing) {
            REQUIRE(late.digests.empty());
        } else {
            REQUIRE(normal.digests == late.digests);
        }
    }
    REQUIRE(expected);
    REQUIRE(delayed->driver.confirmedTick() == kMissing - 1);
    REQUIRE(delayed->scene.nativeLocalDigest(point) == initial);
    REQUIRE(delayed->scene.nativeAgreementDigest() != initial);
    delayed->remote(kMissing, true);
    const auto start = std::chrono::steady_clock::now();
    const auto corrected = delayed->driver.advance(false);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    REQUIRE(corrected.status != NativeRollbackDriver::Status::Failed);
    REQUIRE(corrected.digests.size() == 1);
    CHECK(corrected.digests.front() == *expected);
    CHECK(delayed->driver.statistics().corrections == 1);
    CHECK(delayed->driver.statistics().maxReplay == RollbackInputs::kPredictionTicks);
    const auto final = baseline->scene.nativeAgreementDigest();
    REQUIRE(final);
    CHECK(delayed->scene.nativeAgreementDigest() == final);
    CHECK(delayed->driver.advance(false).digests.empty());
    REQUIRE(delayed->scene.restoreLocal(point));
    CHECK(delayed->scene.nativeAgreementDigest() == initial);
    std::cout << name << " eight-tick replay ms: "
              << std::chrono::duration<f64, std::milli>(elapsed).count() << '\n';
}

TEST_CASE("a speculative Dreamcast level 25 unlock reaches each device only on confirmation",
          "[legends-rewind][expansion-online][assets]") {
    requireCampaign(2);
    const bool earnedOnEntry = GENERATE(false, true);
    CAPTURE(earnedOnEntry);
    test::NativeRoom room({.inputDelay = 0, .expansions = 2});
    if (earnedOnEntry) {
        for (auto& machine : room.machines) {
            auto& save = test::NativeRoom::mutableActor(machine->play, 0).save();
            save.progress().experience = levelExperience(25);
        }
    }
    const auto epoch = room.epoch();
    REQUIRE(room.hostMatch().requestConsole({0, "goto dreamcast levela1"}));
    for (u32 tick = 0; tick < 900 && room.epoch() == epoch; ++tick) {
        room.step();
    }
    REQUIRE(room.epoch() > epoch);
    room.arrive("levela1");
    room.setLatency(4);
    for (auto& machine : room.machines) {
        auto& save = test::NativeRoom::mutableActor(machine->play, 0).save();
        REQUIRE(save.character == 0);
        if (!earnedOnEntry) {
            save.progress().experience = levelExperience(25);
        }
    }
    std::array<SessionInputs::Frame, 2> inputs{};
    inputs[1][0].move = {{-1, 0}, 0.8f};
    room.step(inputs);
    if (!earnedOnEntry) {
        for (const auto& machine : room.machines) {
            CHECK(machine->unlocks.masks.empty());
        }
    }
    for (u32 tick = 0; tick < 90; ++tick) {
        room.step();
    }
    room.setLatency(0);
    room.synchronize();
    for (const auto& machine : room.machines) {
        CHECK(machine->play.scene()->dialogue().messageActive() == !earnedOnEntry);
        CHECK(machine->unlocks.masks == std::vector<u16>{1});
        REQUIRE(machine->party.localMembers().size() == 1);
        CHECK((machine->party.localMembers()[0].save.classUnlock & 1U) == 1U);
    }
    CHECK(room.resyncFrames == 0);
}

TEST_CASE("Legends guests move before a delayed host hears their input",
          "[legends-latency][assets]") {
    const auto name = GENERATE(as<std::string_view>{}, "mount1", "levelb1");
    CAPTURE(name);
    const u8 mask = name == "mount1" ? 1 : 2;
    requireCampaign(mask);
    test::NativeRoom room({.inputDelay = 0, .expansions = mask});
    const auto before = room.epoch();
    REQUIRE(room.hostMatch().requestConsole({0, "goto " + std::string(name)}));
    for (u32 frame = 0; frame < 600 && room.epoch() == before; ++frame) {
        room.step();
    }
    REQUIRE(room.epoch() > before);
    room.arrive(name);
    auto& host = room.host().play;
    auto& guest = room.machines.back()->play;
    auto controllable = [&] {
        return std::ranges::all_of(room.machines, [](const auto& m) {
            return m->play.scene()->world()->imported()->opponentsReady();
        });
    };
    for (u32 tick = 0; tick < 600 && !controllable(); ++tick) {
        room.step();
    }
    REQUIRE(controllable());
    room.synchronize();
    room.setLatency(4);
    std::optional<u32> localMotion;
    std::optional<u32> remoteMotion;
    for (u32 frame = 0; frame < 120; ++frame) {
        std::array<SessionInputs::Frame, 2> inputs{};
        inputs[1][0].move = {{frame % 24 < 12 ? -1.0f : 1.0f, 0}, 0.7f};
        if (frame >= 20) {
            inputs[0][0].attack = inputs[0][0].attackPressed = frame % 25 == 0;
        }
        room.step(inputs);
        if (!localMotion && guest.scene()->actor(1)->moving()) {
            localMotion = frame;
        }
        if (!remoteMotion && host.scene()->actor(1)->moving()) {
            remoteMotion = frame;
        }
        for (auto* side : {&host, &guest}) {
            REQUIRE(side->simulatedTick() - side->confirmedTick() <=
                    RollbackInputs::kPredictionTicks);
        }
    }
    REQUIRE(localMotion);
    REQUIRE(remoteMotion);
    std::cout << name << " first movement frame: guest=" << *localMotion
              << " host=" << *remoteMotion << '\n';
    CHECK(*localMotion <= room.hostMatch().context().inputLead + 1U);
    CHECK(*localMotion < *remoteMotion);
    room.setLatency(0);
    for (u32 frame = 0; frame < 60; ++frame) {
        room.step();
    }
    room.synchronize();
    for (auto* side : {&host, &guest}) {
        CHECK(side->rollbackStatistics().corrections > 0);
        CHECK(side->rollbackStatistics().maxReplay <= RollbackInputs::kPredictionTicks);
    }
    const auto agreement = host.stageDigest();
    REQUIRE(agreement);
    CHECK(guest.stageDigest() == agreement);
    CHECK(room.resyncFrames == 0);
    for (const auto& machine : room.machines) {
        CHECK(machine->store.autoSaves == 0);
        CHECK(machine->unlocks.masks.empty());
        REQUIRE(machine->session.match().nativeAgreement());
        CHECK(machine->session.match().nativeAgreement()->agreedTick() >= 120);
    }
}
}
