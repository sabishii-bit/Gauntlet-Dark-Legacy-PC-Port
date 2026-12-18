#include <memory>
#include <span>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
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
}
