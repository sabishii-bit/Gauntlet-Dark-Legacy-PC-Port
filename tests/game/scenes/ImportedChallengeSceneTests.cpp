#include <array>
#include <memory>
#include <optional>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/io/AssetLocator.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/config/GameConfig.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

class CoinRoom final : public ImportedLevel {
public:
    bool ownsDeparture = true;
    s32 endings = 0;
    bool departing = false;
    void capturePresentation() override {}
    void update(f32 /*seconds*/, bool /*timeStopped*/) override {}
    void draw(RenderDevice& /*device*/, const Mat4& /*clip*/, const WorldCamera& /*camera*/,
              TreeModel::Pass /*pass*/, f32 /*presentationAlpha*/) const override {}
    std::optional<ImportedChallenge> challenge() const override {
        return ImportedChallenge{.rewardClass = 8, .duration = 2, .countsLevelStart = false};
    }
    bool playChallengeCue(s32 /*second*/) override { return true; }
    bool endChallenge() override {
        ++endings;
        departing = ownsDeparture;
        return ownsDeparture;
    }
    bool travelRequested() const override { return departing; }
};

TEST_CASE("An imported room's clock end leaves the departure to a level that owns one",
          "[challenge][imported-play][assets]") {
    const bool owns = GENERATE(true, false);
    const auto root = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    const AssetLocator assets(root);
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
    test::FakeRenderDevice device;
    LevelWorld world;
    auto room = std::make_shared<CoinRoom>();
    room->ownsDeparture = owns;
    LevelRef ref;
    ref.realm = "Legends";
    ref.name = "n64:secret4";
    WorldCollision collision;
    collision.build(
        {{{0, 1, 0}, {Vec3{-100, 0, -100}, Vec3{-100, 0, 100}, Vec3{100, 0, -100}}, 0, 4},
         {{0, 1, 0}, {Vec3{100, 0, -100}, Vec3{-100, 0, 100}, Vec3{100, 0, 100}}, 0, 4}});
    auto layout = WorldLayout::fromDecoded(
        {}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}}, {-100, 0, -100}, {100, 40, 100});
    REQUIRE(world.loadImported(device, root, ref, std::move(layout), std::move(collision), room));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.assets = &assets;
    context.unpackedRoot = root;
    const std::array party{PartyMember{0, CharacterSave{}}};
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{0};
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, options));
    REQUIRE(scene.challenge().state() == SecretChallenge::State::Collecting);
    CHECK(scene.challenge().duration() == 2);
    PlayOutcome outcome = PlayOutcome::Running;
    for (s32 tick = 0; tick < 600 && outcome == PlayOutcome::Running && room->endings == 0;
         ++tick) {
        outcome = scene.update(1.0 / 30, {});
    }
    REQUIRE(room->endings > 0);
    if (owns) {
        CHECK(outcome == PlayOutcome::Running);
        CHECK(scene.leaving());
        CHECK_FALSE(scene.destination().isTower());
    } else {
        CHECK(outcome == PlayOutcome::Travel);
        CHECK(scene.destination().isTower());
    }
    scene.close();
}
} // namespace
