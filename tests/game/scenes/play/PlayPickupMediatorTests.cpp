#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/level/ImportedLevel.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayPickupMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE(
    "Only the final distinct challenge coin rewards standing characters and records one unlock",
    "[play-parts]") {
    test::PlayFixture stage;
    PlayPickupMediator subject{stage.audio,    stage.session, stage.party,    stage.combat,
                               stage.dialogue, stage.output,  stage.hudLayer, stage.travel};

    stage.add(3);
    stage.add(0);
    stage.arrange(1, [](auto& player) { player.life = PlayerLife::InTower; });
    const std::array<usize, 2> coins{1, 5};
    REQUIRE(stage.travel.beginChallenge(0, 30, coins));
    const auto mask = stage.travel.challenge().rewardMask();
    REQUIRE(mask != 0);
    const auto frame = stage.output.record(1, 2, {}, [&](auto&) {
        subject.collectChallengeCoin(5);
        subject.collectChallengeCoin(5);
        CHECK_FALSE(stage.travel.challenge().won());
        subject.collectChallengeCoin(1);
        subject.collectChallengeCoin(1);
    });
    CHECK((stage.party.members()[0].actor.save().classUnlock & mask) == mask);
    CHECK((stage.party.members()[1].actor.save().classUnlock & mask) == 0);
    REQUIRE(frame.journal.events.size() == 1);
    CHECK(std::get<PlayOutputFacade::UnlockClassesCommand>(frame.journal.events[0].payload).mask ==
          mask);
}

class TimedRoom final : public ImportedLevel {
public:
    std::optional<ImportedChallenge> room;
    std::vector<s32> cues;
    bool unlocking = false;
    void capturePresentation() override {}
    void update(f32 /*seconds*/, bool /*held*/) override {}
    void draw(RenderDevice& /*device*/, const Mat4& /*clip*/, const WorldCamera& /*camera*/,
              TreeModel::Pass /*pass*/, f32 /*blend*/) const override {}
    std::optional<ImportedChallenge> challenge() const override { return room; }
    bool mayUnlockClasses() const override { return unlocking; }
    bool playChallengeCue(s32 second) override {
        cues.push_back(second);
        return true;
    }
};

struct TimedStage {
    test::FakeRenderDevice device;
    test::PlayFixture stage;
    GameServices services;
    std::shared_ptr<TimedRoom> room = std::make_shared<TimedRoom>();
    PlayPickupMediator subject{stage.audio,    stage.session, stage.party,    stage.combat,
                               stage.dialogue, stage.output,  stage.hudLayer, stage.travel};

    explicit TimedStage(std::optional<ImportedChallenge> challenge, bool unlocking = false,
                        std::filesystem::path root = test::scratchDirectory("imported-challenge")) {
        room->room = challenge;
        room->unlocking = unlocking;
        services.unpackedRoot = std::move(root);
        stage.session.bindServices(services);
        stage.hudLayer.connectLevel(&stage.world, &device);
        LevelRef level;
        level.realm = "Imported";
        level.name = "room";
        WorldCollision collision;
        collision.build(
            {{{0, 1, 0}, {Vec3{-20, 0, -20}, Vec3{-20, 0, 20}, Vec3{20, 0, -20}}, 0, 4}});
        auto layout = WorldLayout::fromDecoded(
            {}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}}, {-20, 0, -20}, {20, 10, 20});
        const bool loaded = stage.world.loadImported(device, services.unpackedRoot, level,
                                                     std::move(layout), std::move(collision), room);
        REQUIRE(loaded);
    }
};

TEST_CASE("An imported level's clock starts its own duration and counts its level start once "
          "the party has control",
          "[play-parts][challenge]") {
    TimedStage timed{ImportedChallenge{.rewardClass = 8, .duration = 10, .countsLevelStart = true}};
    auto& subject = timed.subject;
    subject.beginChallenge();
    const auto& challenge = timed.stage.travel.challenge();
    REQUIRE(challenge.state() == SecretChallenge::State::Collecting);
    CHECK(challenge.duration() == 10);
    CHECK(challenge.totalCoins() == 0);
    subject.holdChallenge(2.5f);
    CHECK(challenge.remaining() == 10);
    CHECK_FALSE(subject.updateChallenge(.5f, timed.room.get()));
    CHECK(challenge.remaining() == 7);
    CHECK(timed.room->cues == std::vector<s32>{9, 8, 7});
    subject.holdChallenge(5);
    CHECK_FALSE(subject.updateChallenge(1, timed.room.get()));
    CHECK(challenge.remaining() == 6);
    CHECK(subject.updateChallenge(10, timed.room.get()));
    CHECK(challenge.state() == SecretChallenge::State::Returning);
    CHECK(timed.room->cues.back() == 0);
}

TEST_CASE("An imported clock that waits for control ignores the level start",
          "[play-parts][challenge]") {
    TimedStage timed{
        ImportedChallenge{.rewardClass = -1, .duration = 4, .countsLevelStart = false}};
    timed.subject.beginChallenge();
    timed.subject.holdChallenge(3);
    CHECK_FALSE(timed.subject.updateChallenge(.5f, timed.room.get()));
    CHECK(timed.stage.travel.challenge().remaining() == 3.5f);
    CHECK(timed.room->cues == std::vector<s32>{3});
}

TEST_CASE("An imported level without a challenge starts no clock", "[play-parts][challenge]") {
    TimedStage timed{std::nullopt};
    timed.subject.beginChallenge();
    CHECK(timed.stage.travel.challenge().state() == SecretChallenge::State::Inactive);
    CHECK_FALSE(timed.subject.updateChallenge(1, timed.room.get()));
}

TEST_CASE("An imported level that may unlock a class borrows Dark Legacy's secret voice",
          "[play-parts][challenge][assets]") {
    const auto root = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    const bool unlocking = GENERATE(true, false);
    TimedStage timed{ImportedChallenge{.rewardClass = 8, .duration = 54}, unlocking, root};
    CHECK_FALSE(timed.stage.audio.hasNamed("S_SECRETCHAR"));
    timed.subject.beginChallenge();
    CHECK(timed.stage.audio.hasNamed("S_SECRETCHAR") == unlocking);
    CHECK(timed.stage.audio.hasNamed("S_TIMEISRUNNING"));
}
}
