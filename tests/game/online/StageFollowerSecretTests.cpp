#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/netplay/MatchSession.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/online/NativeRoomSecrets.h"
#include "game/online/SecretReturnCommand.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/rollback/InputJournal.h"
#include "game/rollback/StageFollowerFacade.h"
#include "game/scenes/NativeDigestProfileSupport.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::NativeRoom;
using test::StageFollowerFacade;
using test::secret::SecretExit;
using Driver = NativeRollbackDriver;
constexpr u32 kParentTicks = 300;
constexpr u32 kReturnTicks = 600;
enum class Finish : u8 { Console, Coins, Clock };

struct Segment {
    MatchContext context;
    EpochInputJournal journal;
};

struct Sample {
    u64 tick;
    NativeStateDigest::Digest digest;
    PlayScene::NativeDigestProfile profile;
};

struct Chain {
    StageOpeningBuilder::Opening opening;
    Segment parent;
    SecretReturnCommand delta;
    Segment resumed;
    std::vector<Sample> samples;
};

void waitForBoundary(NativeRoom& room) {
    const auto before = room.epoch();
    for (u32 frame = 0; frame < 1800 && room.epoch() == before; ++frame) {
        room.step();
    }
    REQUIRE(room.epoch() > before);
}

void enter(NativeRoom& room, const SecretExit& exit, Finish finish, Chain& chain) {
    auto& play = room.host().play;
    REQUIRE(play.stageOpening());
    chain.opening = *play.stageOpening();
    chain.parent.context = room.hostMatch().context();
    REQUIRE(room.hostMatch().requestConsole({0, "get gold 50"}));
    for (u32 tick = 0; tick < kParentTicks; ++tick) {
        room.stepMoving();
    }
    REQUIRE(play.scene()->actor(0)->save().gold >= 50);
    if (finish == Finish::Console) {
        REQUIRE(room.hostMatch().requestConsole({0, "goto S4"}));
    } else {
        const auto at = test::secret::secretIcon(room, exit);
        REQUIRE(
            room.hostMatch().requestConsole({0, std::format("goto {} {} {}", at.x, at.y, at.z)}));
    }
    waitForBoundary(room);
    REQUIRE(room.hostMatch().context().transition == MatchTransition::SecretEnter);
    REQUIRE(play.stageJournal());
    chain.parent.journal = *play.stageJournal();
    REQUIRE(chain.parent.journal.through() == room.hostMatch().context().sourceTick);
    room.arrive(exit.secret);
}

void returnToParent(NativeRoom& room, const SecretExit& exit, Finish finish, const Vec3& start,
                    Chain& chain) {
    auto& play = room.host().play;
    REQUIRE(room.hostMatch().requestConsole({0, "get stoptime"}));
    REQUIRE(room.hostMatch().requestConsole({0, "god"}));
    for (u32 tick = 0; tick < 30; ++tick) {
        room.step();
    }
    REQUIRE(play.scene()->cheats(0).god);
    switch (finish) {
    case Finish::Coins:
        test::secret::collectEveryCoin(room);
        test::secret::burnWonScroll(room);
        break;
    case Finish::Clock: test::secret::outlastClock(room); break;
    case Finish::Console:
        REQUIRE(room.hostMatch().requestConsole(
            {0, std::format("goto G1 {} {} {}", start.x, start.y, start.z)}));
        waitForBoundary(room);
        break;
    }
    REQUIRE(room.hostMatch().context().transition == MatchTransition::SecretReturn);
    room.arrive(exit.parent);
    REQUIRE(play.stageReturn());
    chain.delta = *play.stageReturn();
    REQUIRE(chain.delta.cheats[0].god);
    REQUIRE(chain.delta.relocation.has_value() == (finish == Finish::Console));
    REQUIRE(chain.delta.challengeWon == (finish == Finish::Coins));
    chain.resumed.context = room.hostMatch().context();
    REQUIRE(room.hostMatch().requestConsole({0, "get key 2"}));
    auto through = play.simulatedTick();
    for (u32 tick = 0; tick < kReturnTicks; ++tick) {
        room.stepMoving();
        ++through;
        REQUIRE(play.simulatedTick() == through);
        REQUIRE(play.confirmedTick() == through);
        PlayScene::NativeDigestProfile profile;
        const auto digest = play.stageDigest(&profile);
        REQUIRE(digest);
        chain.samples.push_back({through, *digest, std::move(profile)});
    }
    REQUIRE(play.stageJournal());
    chain.resumed.journal = *play.stageJournal();
    REQUIRE(chain.resumed.journal.through() == through);
}

struct Follower {
    test::FakeRenderDevice device;
    GameServices services;
    f32 stopTime = 0;
    StageOpeningBuilder builder;
    LevelWorld world;
    PlayScene scene;
    Driver driver;

    explicit Follower(const NativeRoom::Machine& host) : services(host.context) {
        services.config = &host.play.presentedConfig();
        builder.bind(device, services, {.stopTimeTotal = &stopTime});
    }

    void bind(const Segment& segment) {
        REQUIRE(scene.beginRecordedAudio(segment.context.epoch));
        REQUIRE(driver.bind(scene, segment.context, 1, Driver::AudioMode::Required));
    }

    void suspend() {
        driver.clear();
        scene.endRecordedAudio();
        scene.suspendForChallenge();
    }

    NativeStateDigest::Digest digest(PlayScene::NativeDigestProfile& profile) {
        const auto live = scene.nativeAgreementDigest(&profile);
        REQUIRE(live);
        return Driver::agreementDigest(*live, {driver.arrivalVotes(), driver.tentativeTerminal()});
    }
};

void follow(NativeRoom& room, const Chain& chain, const SecretReturnCommand& delta,
            bool changed = false) {
    auto follower = std::make_unique<Follower>(room.host());
    REQUIRE(follower->builder.build(chain.opening, {}, follower->world, follower->scene));
    follower->bind(chain.parent);
    StageFollowerFacade::advance(follower->driver, chain.parent.journal, {},
                                 Driver::Status::Travel);
    follower->suspend();
    delta.execute(follower->scene, follower->stopTime);
    follower->bind(chain.resumed);
    usize compared = 0;
    StageFollowerFacade::advance(follower->driver, chain.resumed.journal, [&](u64 tick) {
        if (tick < chain.samples.front().tick || (changed && compared > 0)) {
            return;
        }
        REQUIRE(compared < chain.samples.size());
        const auto& sample = chain.samples[compared++];
        REQUIRE(tick == sample.tick);
        PlayScene::NativeDigestProfile profile;
        const auto actual = follower->digest(profile);
        INFO("tick " << tick << " first divergent owner "
                     << test::firstDivergence(sample.profile, profile));
        if (changed) {
            REQUIRE(actual != sample.digest);
        } else {
            REQUIRE(actual == sample.digest);
        }
    });
    REQUIRE(compared == (changed ? 1U : kReturnTicks));
}

TEST_CASE("a late follower replays the parent across an omitted secret challenge",
          "[stage-follower][native-secret][journal][assets]") {
    const auto finish = GENERATE(Finish::Console, Finish::Coins, Finish::Clock);
    const auto exit =
        finish == Finish::Console ? SecretExit{"G1", -1, "S4"} : test::secret::skyExit();
    CAPTURE(finish, exit.parent, exit.secret);
    NativeRoom room({.machines = 1, .initialLevel = exit.parent});
    Chain chain;
    const Vec3 start = room.host().play.scene()->actor(0)->position();
    enter(room, exit, finish, chain);
    returnToParent(room, exit, finish, start, chain);
    follow(room, chain, chain.delta);
    if (finish == Finish::Console) {
        auto wrongTime = chain.delta;
        wrongTime.stopTimeTotal = wrongTime.stopTimeTotal == 0 ? 7.5f : 0;
        follow(room, chain, wrongTime, true);
        auto missingGod = chain.delta;
        missingGod.cheats[0].god = false;
        follow(room, chain, missingGod, true);
    }
}
}
