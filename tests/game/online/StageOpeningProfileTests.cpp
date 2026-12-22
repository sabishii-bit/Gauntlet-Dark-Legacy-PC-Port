#include <array>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "FakeRenderDevice.h"
#include "game/characters/CharacterProfile.h"
#include "game/context/GameServices.h"
#include "game/level/ExitPortals.h"
#include "game/level/LevelWorld.h"
#include "game/netplay/MatchSession.h"
#include "game/online/NativeRoom.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/scenes/NativeDigestProfileSupport.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::NativeRoom;
using Opening = StageOpeningBuilder::Opening;
constexpr usize kPartySize = 2;
constexpr u32 kTransitionFrames = 3600;
constexpr u64 kReplayTicks = 1800;
constexpr u64 kPeriod = MatchSession::kNativeAgreementPeriod;

void evolveParty(NativeRoom& room) {
    REQUIRE(room.hostMatch().setConsolePermissions(true));
    for (u32 step = 0; step < 60; ++step) {
        room.stepMoving();
    }
    for (usize index = 0; index < room.machines.size(); ++index) {
        auto& match = room.machines[index]->session.match();
        REQUIRE(match.consolePermissions());
        const auto seat = static_cast<u8>(index);
        REQUIRE(match.requestConsole({seat, "god"}));
        REQUIRE(match.requestConsole({seat, "get gold 321"}));
        REQUIRE(match.requestConsole({seat, "get key 2"}));
        REQUIRE(match.requestConsole({seat, "get stoptime"}));
    }
    for (u32 step = 0; step < 90; ++step) {
        room.stepMoving();
    }
    room.synchronize();
    const auto& play = room.host().play;
    REQUIRE(play.stageJournal());
    REQUIRE(play.stageJournal()->through() > 0);
    REQUIRE(room.host().play.stageDigest());
    for (const auto& member : play.scene()->party()) {
        REQUIRE(member.save.gold >= 321);
        REQUIRE(member.save.progress().inventory.keys >= 2);
        REQUIRE(member.save.progress().inventory.powerupCount() > 0);
        REQUIRE(play.scene()->cheats(member.player).god);
    }
}

void travelThroughShop(NativeRoom& room) {
    const auto before = room.epoch();
    const auto& exits = room.host().play.scene()->portals();
    usize index = 0;
    while (index < exits.size() && (exits.portal(index).secret || exits.portal(index).shut ||
                                    !exits.portal(index).destination)) {
        ++index;
    }
    REQUIRE(index < exits.size());
    const auto position = exits.portal(index).position;
    for (u32 frame = 0; frame < kTransitionFrames && room.epoch() == before; ++frame) {
        room.placeEveryone(position);
        room.step();
    }
    REQUIRE(room.epoch() > before);
    REQUIRE(room.hostMatch().context().transition == MatchTransition::Shop);
    const auto shop = room.epoch();
    for (u32 frame = 0; frame < kTransitionFrames && room.epoch() == shop; ++frame) {
        std::array<SessionInputs::Frame, kPartySize> inputs{};
        for (auto& input : inputs) {
            input[NativeRoom::kDevice].menu.start = frame % 60 == 0;
            input[NativeRoom::kDevice].menu.select = frame % 60 == 30;
        }
        room.step(inputs);
    }
    REQUIRE(room.epoch() > shop);
    room.arrive("L1");
}

void travelByConsole(NativeRoom& room) {
    const auto before = room.epoch();
    REQUIRE(room.hostMatch().requestConsole({0, "goto G2"}));
    for (u32 frame = 0; frame < kTransitionFrames && room.epoch() == before; ++frame) {
        room.step();
    }
    REQUIRE(room.epoch() > before);
    room.arrive("G2");
}

struct TraceSample {
    NativeStateDigest::Digest digest;
    PlayScene::NativeDigestProfile profile;
};
using Trace = std::vector<TraceSample>;

struct Follower {
    test::FakeRenderDevice device;
    GameServices services;
    f32 stopTime = 0;
    StageOpeningBuilder builder;
    LevelWorld world;
    PlayScene scene;

    explicit Follower(const NativeRoom::Machine& host) : services(host.context) {
        services.config = &host.play.presentedConfig();
        builder.bind(device, services, {.stopTimeTotal = &stopTime});
    }
};

Trace replay(const NativeRoom::Machine& host, const Opening& opening, u64 ticks) {
    auto follower = std::make_unique<Follower>(host);
    auto& scene = follower->scene;
    REQUIRE(follower->builder.build(opening, {}, follower->world, scene));
    Trace trace;
    for (u64 tick = 0; tick <= ticks; ++tick) {
        if (tick != 0) {
            PlayScene::Inputs inputs{};
            inputs[0].move = {{tick % 60 < 30 ? 1.0f : -1.0f, 0}, 0.5f};
            inputs[1].attack = tick % 17 == 0;
            for (auto& input : inputs) {
                input.menu.select = tick % 30 == 0;
            }
            REQUIRE(scene.recordStep(1, tick, 1.0 / 60, inputs).outcome == PlayOutcome::Running);
        }
        if (tick % kPeriod == 0) {
            PlayScene::NativeDigestProfile profile;
            const auto digest = scene.nativeAgreementDigest(&profile);
            REQUIRE(digest);
            REQUIRE_FALSE(profile.samples.empty());
            trace.push_back({*digest, std::move(profile)});
        }
    }
    return trace;
}

void requireAgreement(const Trace& left, const Trace& right) {
    REQUIRE(left.size() == kReplayTicks / kPeriod + 1);
    REQUIRE(right.size() == left.size());
    for (usize i = 0; i < left.size(); ++i) {
        INFO("tick " << i * kPeriod << ", first divergent owner: "
                     << test::firstDivergence(left[i].profile, right[i].profile));
        REQUIRE(left[i].digest == right[i].digest);
    }
}

TEST_CASE("a late follower opens the evolved party from its online profiles",
          "[stage-opening][profile-opening][assets]") {
    const bool throughShop = GENERATE(false, true);
    CAPTURE(throughShop);
    NativeRoom room({.machines = kPartySize, .initialLevel = "G1"});
    evolveParty(room);
    if (throughShop) {
        travelThroughShop(room);
    } else {
        travelByConsole(room);
    }
    REQUIRE(room.resyncFrames == 0);
    REQUIRE(room.dropSightings == 0);
    const auto& host = room.host();
    REQUIRE(host.play.stageOpening());
    const auto& warm = *host.play.stageOpening();
    REQUIRE(warm.members.size() == kPartySize);
    REQUIRE(warm.stage.name == (throughShop ? "L1" : "G2"));
    auto profileCopy = warm;
    auto banked = warm;
    for (auto& member : banked.members) {
        member.save.progress().gold = member.save.gold;
    }
    for (auto& member : profileCopy.members) {
        const auto profile = CharacterProfile::capture(member.save);
        REQUIRE(profile);
        const auto packet = CharacterProfilePacket::encode(*profile);
        REQUIRE(packet);
        const auto decoded = CharacterProfilePacket::decode(*packet);
        REQUIRE(decoded);
        REQUIRE(member.save == decoded->gameplayCopy());
        member.save = decoded->gameplayCopy();
    }
    const auto coldTrace = replay(host, profileCopy, kReplayTicks);
    requireAgreement(coldTrace, replay(host, banked, kReplayTicks));

    ++profileCopy.members.front().save.gold;
    const auto changed = replay(host, profileCopy, 0);
    REQUIRE(changed.front().digest != coldTrace.front().digest);
    requireAgreement(coldTrace, replay(host, warm, kReplayTicks));
}
}
