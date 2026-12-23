#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/scenes/ClassUnlocks.h"
#include "game/scenes/play/ImportedPlayMediator.h"
#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

class RelocatingMap final : public ImportedLevel {
public:
    u32 buttons = 0;
    usize visitors = 0;
    void capturePresentation() override {}
    void update([[maybe_unused]] f32 seconds, [[maybe_unused]] bool held) override {}
    void draw([[maybe_unused]] RenderDevice& device, [[maybe_unused]] const Mat4& clip,
              [[maybe_unused]] const WorldCamera& camera, [[maybe_unused]] TreeModel::Pass pass,
              [[maybe_unused]] f32 blend) const override {}
    void interactionButtons(u32 mask) override { buttons = mask; }
    void updateParty(std::span<PlayerActor*> actors, f32 seconds, bool autoActivate) override {
        CHECK(seconds == 1.0f / 60);
        CHECK(autoActivate);
        visitors = actors.size();
        for (auto* actor : actors) {
            actor->place({3, 1, 5});
        }
    }
};

TEST_CASE(
    "An imported map sees only eligible visitors and its relocation replaces their camera sample",
    "[play-parts][assets]") {
    test::FakeRenderDevice device;
    test::PlayFixture stage;
    ImportedPlayMediator subject{stage.session, stage.party,     stage.dialogue, stage.travel,
                                 stage.output,  stage.encounter, stage.loot};

    subject.connectLevel(&stage.world);
    const auto root = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();

    auto imported = std::make_shared<RelocatingMap>();
    LevelRef level;
    level.realm = "Imported";
    level.name = "test";
    WorldCollision collision;
    collision.build({{{0, 1, 0}, {Vec3{-20, 0, -20}, Vec3{-20, 0, 20}, Vec3{20, 0, -20}}, 0, 4}});
    auto layout = WorldLayout::fromDecoded(
        {}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}}, {-20, 0, -20}, {20, 10, 20});
    const bool loaded = stage.world.loadImported(device, root, level, std::move(layout),
                                                 std::move(collision), imported);
    REQUIRE(loaded);
    stage.add(1);
    stage.add(3);
    stage.party.setGhost(stage.party.member(0).actor.player(), true);
    SessionInputs::Frame frame{};
    frame[1].attackPressed = true;
    frame[3].menu.select = true;
    auto subjects = stage.cameras.partySubjects(Vec3(0));
    subject.advanceImportedLevel(1.0f / 60, subjects, frame);
    CHECK(imported->buttons == 8);
    CHECK(imported->visitors == 1);
    CHECK(subjects[1].feet == Vec3(3, 1, 5));
    CHECK(subjects[0].feet == Vec3(0));
}

class UnlockingRoom final : public ImportedLevel {
public:
    std::vector<ImportedClassUnlock> unlocks;
    std::vector<ImportedPickup> pickups;
    usize reveals = 0;
    usize cues = 0;
    void capturePresentation() override {}
    void update(f32 /*seconds*/, bool /*held*/) override {}
    void draw(RenderDevice& /*device*/, const Mat4& /*clip*/, const WorldCamera& /*camera*/,
              TreeModel::Pass /*pass*/, f32 /*blend*/) const override {}
    std::vector<ImportedPickup> takePickups() override { return std::exchange(pickups, {}); }
    std::vector<ImportedClassUnlock> takeClassUnlocks() override {
        return std::exchange(unlocks, {});
    }
    usize takeXrayReveals() override { return std::exchange(reveals, 0); }
    bool playXrayCue() override {
        ++cues;
        return true;
    }
};

class ProfileUnlocks final : public ClassUnlocks {
public:
    u16 known = 0;
    std::vector<u16> granted;
    void unlockClasses(u16 mask) override {
        granted.push_back(mask);
        known |= mask;
    }
    u16 unlockedClasses() const override { return known; }
};

TEST_CASE("An imported level's class unlocks reach the taker's save and the profile",
          "[play-parts][challenge]") {
    test::FakeRenderDevice device;
    test::PlayFixture stage;
    GameServices services;
    services.unpackedRoot = test::scratchDirectory("imported-unlocks");
    stage.session.bindServices(services);
    ProfileUnlocks profile;
    stage.output.bindReceivers(nullptr, &profile, nullptr);
    ImportedPlayMediator subject{stage.session, stage.party,     stage.dialogue, stage.travel,
                                 stage.output,  stage.encounter, stage.loot};
    subject.connectLevel(&stage.world);
    auto imported = std::make_shared<UnlockingRoom>();
    LevelRef level;
    level.realm = "Imported";
    level.name = "room";
    WorldCollision collision;
    collision.build({{{0, 1, 0}, {Vec3{-20, 0, -20}, Vec3{-20, 0, 20}, Vec3{20, 0, -20}}, 0, 4}});
    auto layout = WorldLayout::fromDecoded(
        {}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}}, {-20, 0, -20}, {20, 10, 20});
    const bool loaded = stage.world.loadImported(device, services.unpackedRoot, level,
                                                 std::move(layout), std::move(collision), imported);
    REQUIRE(loaded);
    stage.add(1);
    stage.add(3);
    imported->unlocks = {{1, 0x004}, {3, 0x004}, {3, 0x100}, {2, 0x008}, {1, 0}};
    ImportedPickup coin;
    coin.player = 3;
    coin.coinCount = ImportedCoinCount{.rewardClass = 16, .count = 12, .total = 50};
    imported->pickups.push_back(coin);
    auto subjects = stage.cameras.partySubjects(Vec3(0));
    subject.advanceImportedLevel(1.0f / 60, subjects, SessionInputs::Frame{});
    CHECK(stage.party.members()[0].actor.save().classUnlock == 0x004);
    CHECK(stage.party.members()[1].actor.save().classUnlock == 0x104);
    CHECK(profile.granted == std::vector<u16>{0x004, 0x004, 0x100});
    const auto counts = stage.hudLayer.hud().pickups().counts(3);
    REQUIRE_FALSE(counts.empty());
    CHECK(counts[0].icon == "16_SUM");
    CHECK(counts[0].count == 12);
    CHECK(counts[0].total == 50);
    CHECK(stage.hudLayer.hud().pickups().counts(1)[0].count == 0);
}

TEST_CASE("An imported pickup's help line goes up silent over its taker",
          "[play-parts][challenge][help-lines]") {
    test::FakeRenderDevice device;
    test::PlayFixture stage;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    GameServices services;
    services.unpackedRoot = test::scratchDirectory("imported-help-lines");
    services.strings = &strings;
    stage.session.bindServices(services);
    ImportedPlayMediator subject{stage.session, stage.party,     stage.dialogue, stage.travel,
                                 stage.output,  stage.encounter, stage.loot};
    subject.connectLevel(&stage.world);
    auto imported = std::make_shared<UnlockingRoom>();
    LevelRef level;
    level.realm = "Imported";
    level.name = "room";
    WorldCollision collision;
    collision.build({{{0, 1, 0}, {Vec3{-20, 0, -20}, Vec3{-20, 0, 20}, Vec3{20, 0, -20}}, 0, 4}});
    auto layout = WorldLayout::fromDecoded(
        {}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}}, {-20, 0, -20}, {20, 10, 20});
    const bool loaded = stage.world.loadImported(device, services.unpackedRoot, level,
                                                 std::move(layout), std::move(collision), imported);
    REQUIRE(loaded);
    stage.add(1);
    stage.add(3);
    ImportedPickup coin;
    coin.player = 3;
    coin.helpText = "legends.dreamcast.help.allGold";
    imported->pickups.push_back(coin);
    imported->reveals = 2;
    auto subjects = stage.cameras.partySubjects(Vec3(0));
    subject.advanceImportedLevel(1.0f / 60, subjects, SessionInputs::Frame{});
    CHECK(imported->reveals == 0);
    CHECK(imported->cues == 2);
    const auto& help = stage.hudLayer.hud().help();
    REQUIRE(help.showing());
    CHECK(help.player() == 3);
    CHECK(help.lines() == std::vector<std::string>{"YOU HAVE FOUND ALL THE GOLD"});
    CHECK_FALSE(stage.dialogue.messageActive());
}

TEST_CASE("Only a class new to the profile is announced, once", "[play-parts][challenge]") {
    u16 known = 0x100;
    CHECK(ImportedClassUnlock{0, 0x004}.announcedTo(known));
    CHECK_FALSE(ImportedClassUnlock{1, 0x004}.announcedTo(known));
    CHECK_FALSE(ImportedClassUnlock{1, 0x100}.announcedTo(known));
    CHECK(ImportedClassUnlock{2, 0x00c}.announcedTo(known));
    CHECK_FALSE(ImportedClassUnlock{2, 0}.announcedTo(known));
    CHECK(known == 0x10c);
}

TEST_CASE("The imported mediator asks the level to end its own challenge",
          "[play-parts][challenge]") {
    class EndingRoom final : public ImportedLevel {
    public:
        s32 asked = 0;
        bool ends = true;
        void capturePresentation() override {}
        void update(f32 /*seconds*/, bool /*held*/) override {}
        void draw(RenderDevice& /*device*/, const Mat4& /*clip*/, const WorldCamera& /*camera*/,
                  TreeModel::Pass /*pass*/, f32 /*blend*/) const override {}
        bool endChallenge() override {
            ++asked;
            return ends;
        }
    };
    test::FakeRenderDevice device;
    test::PlayFixture stage;
    ImportedPlayMediator subject{stage.session, stage.party,     stage.dialogue, stage.travel,
                                 stage.output,  stage.encounter, stage.loot};
    CHECK_FALSE(subject.endChallenge());
    subject.connectLevel(&stage.world);
    CHECK_FALSE(subject.endChallenge());
    auto imported = std::make_shared<EndingRoom>();
    LevelRef level;
    level.realm = "Imported";
    level.name = "room";
    WorldCollision collision;
    collision.build({{{0, 1, 0}, {Vec3{-20, 0, -20}, Vec3{-20, 0, 20}, Vec3{20, 0, -20}}, 0, 4}});
    auto layout = WorldLayout::fromDecoded(
        {}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}}, {-20, 0, -20}, {20, 10, 20});
    const bool loaded =
        stage.world.loadImported(device, test::scratchDirectory("imported-ending"), level,
                                 std::move(layout), std::move(collision), imported);
    REQUIRE(loaded);
    CHECK(subject.endChallenge());
    imported->ends = false;
    CHECK_FALSE(subject.endChallenge());
    CHECK(imported->asked == 2);
}
}
