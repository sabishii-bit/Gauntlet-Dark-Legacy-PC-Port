#pragma once
#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "game/app/ImportedShop.h"
#include "game/hud/DarkLegacyHudPainter.h"
#include "game/hud/HudPainter.h"
#include "game/hud/HudView.h"
#include "game/level/ImportedLevel.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

class PlainImportedLevel final : public ImportedLevel {
public:
    s32 captures = 0;
    s32 follows = 0;
    s32 partyUpdates = 0;
    usize partySize = 0;
    WorldCamera view{{-30, 30, 0}, kPi / 4, kPi / 2, 0};
    std::optional<WorldCamera> sampledView;
    mutable std::vector<f32> cameraSamples;
    mutable std::vector<WorldCamera> drawnCameras;
    std::optional<ImportedObjectHit> picked;
    mutable s32 highlighted = -1;

    void capturePresentation() override { ++captures; }
    void update([[maybe_unused]] f32 seconds, [[maybe_unused]] bool held) override {}
    void draw([[maybe_unused]] RenderDevice& device, [[maybe_unused]] const Mat4& clip,
              const WorldCamera& camera, [[maybe_unused]] TreeModel::Pass pass,
              [[maybe_unused]] f32 blend) const override {
        drawnCameras.push_back(camera);
    }
    void followCamera([[maybe_unused]] std::span<const CameraSubject> subjects,
                      [[maybe_unused]] f32 seconds) override {
        ++follows;
    }
    std::optional<WorldCamera> camera(f32 alpha = -1) const override {
        cameraSamples.push_back(alpha);
        return alpha >= 0 && sampledView ? *sampledView : view;
    }
    std::optional<ImportedObjectHit> pickObject([[maybe_unused]] const Vec3& origin,
                                                [[maybe_unused]] const Vec3& direction,
                                                [[maybe_unused]] const WorldCamera& camera,
                                                [[maybe_unused]] f32 blend) const override {
        return picked;
    }
    void highlightObject([[maybe_unused]] RenderDevice& device, [[maybe_unused]] const Mat4& clip,
                         [[maybe_unused]] const WorldCamera& camera, [[maybe_unused]] f32 blend,
                         s32 id,
                         [[maybe_unused]] const SelectionHighlight& highlight) const override {
        highlighted = id;
    }
    void updateParty(std::span<PlayerActor*> players, [[maybe_unused]] f32 seconds,
                     [[maybe_unused]] bool autoActivate) override {
        ++partyUpdates;
        partySize = players.size();
    }
};

struct GameplayFixture {
    std::filesystem::path root = test::assetOrSkip("PLAYERS").parent_path();
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    LevelWorld world;
    GameServices context;
    PlayScene scene;

    GameplayFixture() {
        REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
        config.camera.compass = false;
        config.combat.autoMelee = false;
        config.combat.autoActivateItems = false;
    }

    void open(std::shared_ptr<ImportedLevel> imported, WorldCollision collision, const Vec3& start,
              f32 yaw, std::span<const PartyMember> party, Vec3 minimum = Vec3{-100},
              Vec3 maximum = Vec3{100}, bool finishEntrance = true) {
        auto layout = WorldLayout::fromDecoded(
            {}, {{.kind = LocatorKind::Start, .position = start}}, minimum, maximum);
        LevelRef ref;
        ref.realmId = -1;
        ref.realm = "Legends";
        ref.name = "native-visit";
        ref.title = "Native visit";
        const bool loaded = world.loadImported(device, root, ref, std::move(layout),
                                               std::move(collision), std::move(imported));
        REQUIRE(loaded);
        context.config = &config;
        context.strings = &strings;
        context.unpackedRoot = root;
        PlayOptions options;
        options.position = start;
        options.yaw = yaw;
        options.welcome = false;
        REQUIRE(scene.open(device, context, world, party, options));
        if (!finishEntrance) {
            return;
        }
        for (s32 tick = 0; tick < 600 && entering(); ++tick) {
            step();
        }
        REQUIRE_FALSE(entering());
        REQUIRE_FALSE(scene.travel().cinematicBars());
        REQUIRE(scene.canPause(party.front().player));
    }

    bool entering() const {
        return scene.spawning() ||
               std::ranges::any_of(scene.participants(), [](const auto& participant) {
                   return participant.figure && participant.figure->animator().entering();
               });
    }

    void step(const PlayScene::Inputs& input = {}) {
        REQUIRE(scene.update(1.0 / 60, input) == PlayOutcome::Running);
    }

    void fullHud() {
        device.draws.clear();
        scene.render(device, Mat4{1}, 640, 448);
        REQUIRE_FALSE(device.draws.empty());
        const auto projection =
            makeVirtualScreenTransform(Mat4{1}, static_cast<f32>(config.display.virtualWidth),
                                       static_cast<f32>(config.display.virtualHeight), 640, 448);
        std::vector<ImmediateVertex> overlay;
        for (const auto& draw : device.draws) {
            if (draw.transform == projection) {
                overlay.insert(overlay.end(), draw.vertices.begin(), draw.vertices.end());
            }
        }
        test::FakeRenderDevice expectedDevice;
        DarkLegacyHudPainter expected;
        REQUIRE(expected.load(expectedDevice, root, &strings));

        const PowerupSelector closed;
        const PickupHud noPickups;
        const ClassDataSet classes;
        HudView view;
        view.players = scene.participants();
        view.pickups = &noPickups;
        for (usize seat = 0; seat < view.seats.size(); ++seat) {
            view.seats[seat] =
                hudSeatOf(static_cast<s32>(seat), scene.participants(), closed, classes,
                          {.keysShown = scene.overlay().hud().relicsShown()});
        }
        Canvas canvas;
        HudFrame frame{.canvas = canvas, .device = expectedDevice, .darkLegacy = expected};
        canvas.begin(expectedDevice, projection);
        expected.drawStatus(frame, view);
        canvas.end();
        std::vector<ImmediateVertex> expectedVertices;
        std::array<bool, 4> plates{};
        for (const auto& draw : expectedDevice.draws) {
            expectedVertices.insert(expectedVertices.end(), draw.vertices.begin(),
                                    draw.vertices.end());
            for (const auto& vertex : draw.vertices) {
                if (vertex.position.y >= StatusBoxPainter::kY && vertex.position.x >= 0 &&
                    vertex.position.x < 4 * StatusBoxPainter::kWidth) {
                    plates[static_cast<usize>(vertex.position.x / StatusBoxPainter::kWidth)] = true;
                }
            }
        }
        REQUIRE_FALSE(expectedVertices.empty());
        CHECK(std::ranges::all_of(plates, [](bool drawn) { return drawn; }));

        CHECK(std::search(overlay.begin(), overlay.end(), expectedVertices.begin(),
                          expectedVertices.end()) != overlay.end());
        REQUIRE(strings.get("select.levelShort") != "select.levelShort");
    }
};

[[maybe_unused]] inline WorldCollision plainFloor() {
    WorldCollision world;
    CollisionTriangle first;
    first.vertices = {{{-100, 0, -100}, {-100, 0, 100}, {100, 0, 100}}};
    first.objectFlags = 4;
    CollisionTriangle second;
    second.vertices = {{{-100, 0, -100}, {100, 0, 100}, {100, 0, -100}}};
    second.objectFlags = 4;
    world.build({first, second});
    return world;
}

[[maybe_unused]] inline PartyMember member(s32 player) {
    PartyMember result;
    result.player = player;
    result.slot = static_cast<usize>(player);
    result.save.name = "VISIT" + std::to_string(player);
    result.save.color = player;
    result.save.progress().health = 500;
    result.save.gold = 100;
    result.turbo = TurboMeter::kFull;
    return result;
}

[[maybe_unused]] inline formats::LegendsMap nativeMap(const std::filesystem::path& directory) {
    const auto models = readFile(directory / "objects.wad");
    auto map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"), models,
                                             readFile(directory / "ipr.rom"));
    for (auto& texture : formats::decodeLegendsN64Textures(models)) {
        map.textures.push_back({std::move(texture.image), texture.clampU, texture.clampV,
                                texture.hasTransparency, std::move(texture.name), texture.external,
                                texture.width, texture.height});
    }
    return map;
}

}
