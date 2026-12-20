#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/io/File.h"
#include "engine/world/AnimationPlayer.h"
#include "engine/world/TreePose.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/critters/Combatant.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

struct SkorneScene {
    std::filesystem::path root = test::assetOrSkip("PLAYERS").parent_path();
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    LevelWorld world;
    GameServices context;
    PlayScene scene;
    std::shared_ptr<LegendsLevel> imported;
    std::vector<usize> capObjects;
    std::vector<Vec3> capVertices;

    explicit SkorneScene(s32 level = 1, bool settleEntrance = true,
                         std::string_view mapName = "boss2") {
        const auto native = test::dataDirectory().parent_path() / "assets/n64/extracted";
        const auto directory = native / "levels" / mapName;
        if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
            SKIP("Native N64 Skorne assets are not installed");
        }
        const auto objects = readFile(directory / "objects.wad");
        auto map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"), objects,
                                                 readFile(directory / "ipr.rom"));
        std::set<std::array<f32, 3>> permanentVertices;
        for (const auto& object : map.objects) {
            if ((object.flags & 0x200U) != 0 && object.name.starts_with("ROCKFLY")) {
                continue;
            }
            for (const auto& vertex : object.mesh.vertices) {
                const Vec3 point{object.transform * Vec4{vertex.position, 1}};
                permanentVertices.insert({point.x, point.y, point.z});
            }
        }
        for (usize index = 0; index < map.objects.size(); ++index) {
            const auto& object = map.objects[index];
            if ((object.flags & 0x200U) != 0 && object.name.starts_with("ROCKFLY")) {
                capObjects.push_back(index);

                std::optional<Vec3> marker;
                for (const auto& vertex : object.mesh.vertices) {
                    const Vec3 point{object.transform * Vec4{vertex.position, 1}};
                    if (!permanentVertices.contains({point.x, point.y, point.z})) {
                        marker = point;
                        break;
                    }
                }
                REQUIRE(marker);
                capVertices.push_back(*marker);
            }
        }
        for (auto& texture : formats::decodeLegendsN64Textures(objects)) {
            map.textures.push_back({std::move(texture.image),
                                    texture.clampU,
                                    texture.clampV,
                                    texture.hasTransparency,
                                    {}});
        }
        auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map);
        REQUIRE(adapter);
        PartyMember member;
        member.player = 0;
        member.save.name = "TEST";
        member.save.progress().health = 2000;
        member.save.progress().experience = levelExperience(level);
        const std::array party{member};
        LegendsTraversal traversal;
        traversal.open(map, 0, member.save);
        imported = std::make_shared<LegendsLevel>(device, map, std::move(adapter), directory, root);
        imported->initializeParty(party);
        auto layout = WorldLayout::fromDecoded(
            {}, {{.kind = LocatorKind::Start, .position = traversal.start()}}, map.minBounds,
            map.maxBounds);
        LevelRef ref;
        ref.realmId = -1;
        ref.realm = "Legends";
        ref.name = mapName;
        const bool loaded = world.loadImported(device, root, ref, std::move(layout),
                                               traversal.collision(), imported);
        REQUIRE(loaded);
        REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
        config.camera.compass = false;
        config.combat.autoMelee = false;
        context.config = &config;
        context.strings = &strings;
        context.unpackedRoot = root;
        PlayOptions options;
        options.position = traversal.start();
        options.yaw = traversal.actor().yaw();
        options.welcome = false;
        REQUIRE(scene.open(device, context, world, party, options));
        if (!settleEntrance) {
            return;
        }
        scene.setCheats(0, {.god = true});
        for (int tick = 0; tick < 1200; ++tick) {
            step();
            if (!scene.spawning() && imported->opponentsReady() && !scene.animator(0)->entering()) {
                break;
            }
        }
        REQUIRE_FALSE(scene.spawning());
        REQUIRE(imported->opponentsReady());
        REQUIRE_FALSE(scene.animator(0)->entering());
        REQUIRE(scene.bosses().present());
        test::OpponentsSeam(scene).wakeBoss();
        scene.setCheats(0, {});
    }

    void step() { REQUIRE(scene.update(1.0 / 60, {}) == PlayOutcome::Running); }

    Vec3 floor(f32 x, f32 z) const {

        Vec3 result{x, 100, z};
        const auto contact = world.collision().floorAt(result, 0, 200);
        REQUIRE(contact);
        result.y = contact->y;
        return result;
    }

    std::optional<Vec3> groundedNear(const Vec3& centre, f32 reach, f32 halfHeight,
                                     const std::function<bool(const Vec3&)>& admit = {}) const {
        const auto& collision = world.collision();
        const auto& actor = *scene.actor(0);
        std::optional<Vec3> result;
        f32 nearest = std::numeric_limits<f32>::max();
        const auto extent = static_cast<s32>(std::ceil(reach));
        for (s32 x = -extent; x <= extent; ++x) {
            for (s32 z = -extent; z <= extent; ++z) {
                const f32 horizontal = glm::length(Vec2{static_cast<f32>(x), static_cast<f32>(z)});

                if (horizontal > reach - actor.radius()) {
                    continue;
                }
                Vec3 feet{centre.x + static_cast<f32>(x), 100, centre.z + static_cast<f32>(z)};
                const auto support = collision.floorAt(feet, 0, 200);
                if (!support) {
                    continue;
                }
                feet.y = support->y;
                if (admit && !admit(feet)) {
                    continue;
                }
                const f32 vertical = std::abs(feet.y + actor.height() * .5f - centre.y);
                if (vertical > halfHeight + actor.height() * .5f - .5f) {
                    continue;
                }
                const Vec3 body = feet + actor.followPoint() - actor.position() +
                                  Vec3{0, PlayerActor::kWallSphereLift, 0};
                if (glm::distance(collision.resolveSphere(body, actor.reach()), body) > .01f) {
                    continue;
                }
                bool supported = true;
                for (const auto offset :
                     {Vec3{actor.radius(), 0, 0}, Vec3{-actor.radius(), 0, 0},
                      Vec3{0, 0, actor.radius()}, Vec3{0, 0, -actor.radius()}}) {
                    const auto edge = collision.floorAt(feet + offset, .1f, .1f);
                    supported &= edge.has_value();
                }
                const f32 distance = horizontal + vertical;
                if (supported && distance < nearest) {
                    result = feet;
                    nearest = distance;
                }
            }
        }
        return result;
    }

    const CombatantAssets& stock() {
        const auto resources = scene.bosses().resources();
        REQUIRE(resources.size() == 1);
        return *resources.front();
    }

    struct BossState {
        AnimationPlayer::Checkpoint player;
        u32 soundsGiven = 0;
        s32 pattern = -1;
        Vec3 position{0};
        f32 yaw = 0;
        f32 scale = 1;
        f32 shrink = 1;
    };

    BossState bossState() {
        const auto& fighter = scene.bosses().fighter();
        return {fighter.animation().checkpoint(),
                fighter.soundsGiven(),
                fighter.pattern(),
                fighter.position(),
                fighter.yaw(),
                fighter.scale(),
                fighter.shrink()};
    }

    std::vector<Vec3> bossGeometry(f32 alpha = -1) {
        device.draws.clear();
        scene.bosses().fighter().draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, alpha);
        std::vector<Vec3> vertices;
        for (const auto& draw : device.draws) {
            for (const auto& vertex : draw.vertices) {
                vertices.push_back(vertex.position);
            }
        }
        return vertices;
    }

    usize submittedCapObjects() {
        device.draws.clear();
        imported->draw(device, Mat4{1}, scene.viewCamera(), TreeModel::Pass::Opaque, -1);
        imported->draw(device, Mat4{1}, scene.viewCamera(), TreeModel::Pass::Blended, -1);
        usize count = 0;
        for (const auto point : capVertices) {
            if (std::ranges::any_of(device.draws, [&](const auto& draw) {
                    return std::ranges::any_of(draw.vertices, [&](const auto& vertex) {
                        return glm::distance(vertex.position, point) < .00001f;
                    });
                })) {
                ++count;
            }
        }
        return count;
    }

    bool visiblySubmits(const EffectTrees::Effect& effect) {
        REQUIRE(effect.archive == &stock().archive);
        REQUIRE(effect.tree);
        REQUIRE(effect.model);
        device.draws.clear();
        scene.render(device, Mat4{1}, 640, 448);
        const auto submitted = device.draws;
        device.draws.clear();

        const auto camera = CameraFrame::of(scene.viewCamera());
        const auto matrices = effect.pose.drawMatrices(effect.transform(), camera);
        effect.model->draw(device, Mat4{1}, Mat4{1}, {}, matrices, nullptr, effect.opacity());
        for (const auto& expected : device.draws) {
            const auto* texture = dynamic_cast<const test::FakeTexture*>(expected.texture);
            REQUIRE(texture);
            bool visibleTexel = false;
            for (usize alpha = 3; alpha < texture->pixels.size(); alpha += 4) {
                visibleTexel |= texture->pixels[alpha] > 2;
            }
            if (!visibleTexel) {
                continue;
            }
            for (const auto& actual : submitted) {
                if (actual.texture != expected.texture || actual.vertices.empty()) {
                    continue;
                }
                CHECK(actual.state.blend == expected.state.blend);
                CHECK(actual.state.depthTest == expected.state.depthTest);
                CHECK(actual.state.depthWrite == expected.state.depthWrite);
                bool visibleVertex = false;
                for (const auto& vertex : actual.vertices) {
                    CHECK(std::isfinite(vertex.position.x));
                    CHECK(std::isfinite(vertex.position.y));
                    CHECK(std::isfinite(vertex.position.z));
                    visibleVertex |=
                        vertex.color.a > 2 &&
                        (vertex.color.r > 0 || vertex.color.g > 0 || vertex.color.b > 0);
                }
                if (visibleVertex) {
                    return true;
                }
            }
        }
        return false;
    }

    void forceMove(std::string_view name, f32 frame = 0) {

        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto& fighter = const_cast<Combatant&>(scene.bosses().fighter());
        const auto index = stock().data.moveNamed(name);
        REQUIRE(index);
        REQUIRE(fighter.setMove(*index, {.frame = frame, .target = 0, .yaw = std::nullopt}));
    }
};

}
