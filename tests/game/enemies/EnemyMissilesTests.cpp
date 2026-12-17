#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/world/WorldCamera.h"
#include "engine/world/WorldCollision.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "game/combat/EffectFade.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/EnemyMind.h"
#include "game/enemies/EnemyMissiles.h"
#include "game/level/MissileStop.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

constexpr s32 kTicks = 2;
constexpr f32 kStep = 1.0f / 30.0f;

TEST_CASE("enemy missile and blast masks keep the original's DMG_ bits",
          "[game][enemies][flag-masks]") {
    STATIC_REQUIRE(EnemyMissileKind::kKnockBack == 0x10U);
    STATIC_REQUIRE(EnemyMissileKind::kKnockDown == 0x20U);
    STATIC_REQUIRE(EnemyMissileKind::kArrowHit == 0x20000U);
    STATIC_REQUIRE(EnemyMissileKind::kBoltHit == 0x40000U);
    STATIC_REQUIRE(EnemyMissileKind::kPierces == 0x100000U);
    STATIC_REQUIRE(EnemyBlast::kGas == 0x800U);
}

void checkBillboard(const test::RecordedDraw& draw, const CameraFrame& camera) {
    REQUIRE(draw.vertices.size() >= 3);
    const Vec3 across = draw.vertices[1].position - draw.vertices[0].position;
    const Vec3 up = draw.vertices[2].position - draw.vertices[0].position;
    REQUIRE(glm::length(glm::cross(across, up)) > 0.001f);
    const Vec3 normal = glm::normalize(glm::cross(across, up));
    CHECK(std::abs(glm::dot(normal, camera.forward)) == Approx(1.0f).margin(0.0001f));
}

void checkSpriteFacing(const std::filesystem::path& root, std::string_view missileTree,
                       std::string_view missileArchive) {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 1, {}, 1);
    EnemySpawn spawn;
    spawn.kind = 21;
    spawn.placed = true;
    REQUIRE(enemies.loadKind(spawn.kind));
    REQUIRE(enemies.spawn(spawn, {}).has_value());
    ItemArchive archive;
    REQUIRE(archive.load(root / "MONSTERS" / missileArchive));
    const auto tree = archive.trees.find(missileTree);
    REQUIRE(tree.has_value());
    TreeModel model;
    REQUIRE(model.bind(archive.trees.tree(*tree), archive.models, archive.textures, device));
    model.setFrame(0, 0);
    EnemyMissiles missiles;
    missiles.launch(EnemyMissileKind::arrow(), Vec3{0, 4, 0}, Vec3{15, 7, 20}, 1, &model, 0);
    REQUIRE(missiles.count() == 1);
    for (const f32 yaw : {0.0f, 1.3f, 3.0f}) {
        WorldCamera view;
        view.position = Vec3{20, 12, -15};
        view.yaw = yaw;
        view.pitch = 0.7f;
        view.roll = 0.2f;
        const CameraFrame camera = CameraFrame::of(view);
        for (const f32 scale : {1.0f, 0.667f}) {
            enemies.setShrink(scale);
            device.draws.clear();
            enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, &camera);
            REQUIRE(device.draws.size() == 1);
            checkBillboard(device.draws.front(), camera);
            const f32 bodyEdge = glm::distance(device.draws[0].vertices[0].position,
                                               device.draws[0].vertices[1].position);
            device.draws.clear();
            enemies.setShrink(1);
            enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, &camera);
            CHECK(bodyEdge == Approx(scale * glm::distance(device.draws[0].vertices[0].position,
                                                           device.draws[0].vertices[1].position)));
        }
        device.draws.clear();
        missiles.draw(device, Mat4{1}, {}, &camera);
        REQUIRE(device.draws.size() == 1);
        checkBillboard(device.draws.front(), camera);
    }
}

TEST_CASE("swarm sprites and missiles receive the tilted camera frame", "[enemy-facing]") {
    const auto root = test::scratchDirectory("enemy-facing");
    const auto archive = root / "MONSTERS/ACI";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"ACI1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,
                  "position":[0,0,0],"objectFlags":67108864}],
        "sequences":[{"name":"READY","frames":30,"frameRate":30}]}]})");
    checkSpriteFacing(root, "ACI1", "ACI");

    // A real three-dimensional projectile keeps its flight orientation.
    test::FakeRenderDevice device;
    ItemArchive items;
    REQUIRE(items.load(archive));
    TreeInfo tree = items.trees.tree(0);
    tree.nodes[0].objectFlags = 0;
    TreeModel model;
    REQUIRE(model.bind(tree, items.models, items.textures, device));
    EnemyMissiles missiles;
    missiles.launch(EnemyMissileKind::arrow(), Vec3{0, 4, 0}, Vec3{15, 7, 20}, 1, &model, 0);
    missiles.draw(device, Mat4{1}, {});
    REQUIRE(device.draws.size() == 1);
    const auto original = device.draws.front().vertices;
    WorldCamera view;
    view.yaw = 1.3f;
    view.pitch = 0.7f;
    const auto camera = CameraFrame::of(view);
    device.draws.clear();
    missiles.draw(device, Mat4{1}, {}, &camera);
    REQUIRE(device.draws.size() == 1);
    REQUIRE(device.draws[0].vertices.size() == original.size());
    for (usize i = 0; i < original.size(); ++i) {
        CHECK(device.draws[0].vertices[i].position == original[i].position);
    }
}

TEST_CASE("retail Sky Dominion acid blobs and demon fireballs face pitched rotated cameras",
          "[enemy-facing][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/ACI/ANIM.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/DEM/ANIM.PS2");
    checkSpriteFacing(root, "DEM_FBALL", "DEM");
}

TEST_CASE("Desert sorcerer projectile halos respect solid-world occlusion",
          "[enemy-facing][enemy-projectile-depth][assets]") {
    const auto dir = test::assetOrSkip("MONSTERS/SOR/ANIM.PS2").parent_path();
    test::FakeRenderDevice device;
    ItemArchive archive;
    REQUIRE(archive.load(dir));
    const auto index = archive.trees.find("SOR_FBALL");
    REQUIRE(index);
    const auto& tree = archive.trees.tree(*index);
    REQUIRE(std::ranges::any_of(
        tree.nodes, [](const auto& node) { return !node.object.empty() && !node.testsDepth(); }));
    TreeModel model;
    REQUIRE(model.bind(tree, archive.models, archive.textures, device));
    model.setFrame(0, 0);
    model.draw(device, Mat4{1}, Mat4{1});
    REQUIRE(
        std::ranges::any_of(device.draws, [](const auto& draw) { return !draw.state.depthTest; }));
    const auto authored = device.draws;
    device.draws.clear();
    EnemyMissiles missiles;
    missiles.launch(*enemyMissileOf(7, EnemyMissileKind::kBolt), {0, 4, 0}, {0, 4, 20}, 1, &model,
                    0);
    WorldCamera view;
    view.position = Vec3{10, 12, -15};
    view.yaw = 0.3f;
    view.pitch = 0.7f;
    const auto camera = CameraFrame::of(view);
    missiles.draw(device, Mat4{1}, {}, &camera);
    REQUIRE(device.draws.size() == authored.size());
    for (usize i = 0; i < device.draws.size(); ++i) {
        CHECK(device.draws[i].state.depthTest);
        CHECK(device.draws[i].state.depthWrite == authored[i].state.depthWrite);
        CHECK(device.draws[i].state.blend == authored[i].state.blend);
    }
    // The draw policy must not mutate a model shared with another effect.
    device.draws.clear();
    model.draw(device, Mat4{1}, Mat4{1});
    REQUIRE(device.draws.size() == authored.size());
    for (usize i = 0; i < device.draws.size(); ++i) {
        CHECK(device.draws[i].state.depthTest == authored[i].state.depthTest);
    }
}

EnemyView playerAt(const Vec3& position, s32 player = 0) {
    EnemyView view;
    view.player = player;
    view.position = position;
    view.radius = 1.0f;
    view.height = 6.0f;
    return view;
}

/** A Dark Legacy character as the level shows it to the swarm: walls stop half its width, and
 * what meets it meets the whole of it (col_radius). */
EnemyView characterAt(const Vec3& position, s32 player = 0) {
    EnemyView view = playerAt(position, player);
    view.radius = 0.75f;
    view.collisionRadius = 1.5f;
    return view;
}

CollisionTriangle triangle(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& normal) {
    CollisionTriangle out;
    out.vertices = {a, b, c};
    out.normal = normal;
    out.object = 0;
    return out;
}

std::vector<CollisionTriangle> floor() {
    const Vec3 up{0.0f, 1.0f, 0.0f};
    return {
        triangle({-60, 0, -60}, {60, 0, -60}, {60, 0, 60}, up),
        triangle({-60, 0, -60}, {60, 0, 60}, {-60, 0, 60}, up),
    };
}

TEST_CASE("a shot flies straight at its mark and a lob falls on it; a player in the way takes "
          "it, the world ends it, and a lob bursts either way",
          "[game][enemies]") {
    EnemyMissiles missiles;
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 20.0f})};
    // The shot: from four up, at the player's middle, at twenty-five a second.
    missiles.launch(EnemyMissileKind::arrow(), Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 3.0f, 20.0f},
                    1.0f, nullptr, 2);
    REQUIRE(missiles.count() == 1);
    // Twenty-five a second along the ground, rising to fall on the mark under its weight.
    REQUIRE(glm::length(Vec2{missiles.missile(0).velocity.x, missiles.missile(0).velocity.z}) ==
            Approx(25.0f));
    REQUIRE(missiles.missile(0).velocity.z > 24.0f);
    s32 flying = 0;
    std::vector<EnemyMissileHit> hits;
    while (hits.empty() && flying < 120) {
        missiles.update(kStep, nullptr, party);
        hits = missiles.takeHits();
        ++flying;
    }
    REQUIRE(hits.size() == 1);
    REQUIRE(hits[0].player == 0);
    REQUIRE(hits[0].shooter == 2);
    REQUIRE(hits[0].damage == 10.0f);
    REQUIRE(hits[0].burstRadius == 0.0f);
    CHECK_FALSE(hits[0].worldContact);
    CHECK(hits[0].effect().empty());
    CHECK(hits[0].sound().empty());
    REQUIRE(hits[0].direction.z > 0.9f);
    REQUIRE(flying >= 20); // about eight tenths of a second
    REQUIRE(flying <= 30);
    REQUIRE(missiles.count() == 0);
    // The lob: it rises, comes down where it was aimed, and bursts on the floor there.
    WorldCollision collision;
    collision.build(floor());
    const std::vector<EnemyView> nobody;
    missiles.launch(EnemyMissileKind::bomb(), Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 0.0f, 20.0f}, 1.0f,
                    nullptr, 3);
    REQUIRE(missiles.missile(0).velocity.y > 10.0f);
    REQUIRE(missiles.missile(0).kind.spin.y == 1.0f);
    f32 highest = 0.0f;
    hits.clear();
    flying = 0;
    while (hits.empty() && flying < 200) {
        missiles.update(kStep, &collision, nobody);
        if (missiles.count() > 0) {
            highest = std::max(highest, missiles.missile(0).position.y);
        }
        hits = missiles.takeHits();
        ++flying;
    }
    REQUIRE(hits.size() == 1);
    REQUIRE(hits[0].player == -1);
    REQUIRE(hits[0].burstRadius == 3.0f);
    CHECK(hits[0].worldContact);
    CHECK(hits[0].effect() == "EXPSMALL");
    CHECK(hits[0].sound() == "S_LOBBER_BOMB");
    REQUIRE((hits[0].flags & EnemyMissileKind::kKnockBack) != 0);
    REQUIRE(highest > 5.0f);
    REQUIRE(hits[0].position.z == Approx(20.0f).margin(1.5f));
    // Where it met the floor-flagged ground, two up (ProcessEffects, 0x800967AC).
    REQUIRE(hits[0].position.y == Approx(2.0f).margin(0.01f));
    // A shot with nothing in its way just goes after its life; a lob bursts where it is.
    missiles.launch(EnemyMissileKind::arrow(), Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 4.0f, 100.0f},
                    1.0f, nullptr, 0);
    for (s32 i = 0; i < 200; ++i) {
        missiles.update(kStep, nullptr, nobody);
    }
    REQUIRE(missiles.count() == 0);
    CHECK(missiles.takeHits().empty());
    missiles.launch(EnemyMissileKind::bomb(), Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 4.0f, 100.0f},
                    1.0f, nullptr, 0);
    s32 lived = 0;
    std::vector<EnemyMissileHit> expired;
    while (expired.empty() && lived < 200) {
        missiles.update(kStep, nullptr, nobody);
        expired = missiles.takeHits();
        ++lived;
    }
    REQUIRE(expired.size() == 1);
    CHECK_FALSE(expired[0].worldContact);
    CHECK(expired[0].burstRadius == 3.0f);
    CHECK(expired[0].effect() == "EXPSMALL");
    CHECK(lived == Approx(EnemyMissiles::kLife * 30.0f).margin(1.0f));
    // The lob's leaving velocity lands it in the flight its pace gives.
    const Vec3 leave =
        EnemyMissiles::lobVelocity(Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 40.0f}, 20.0f);
    REQUIRE(leave.z == Approx(20.0f));
    REQUIRE(leave.y == Approx(0.5f * EnemyMissiles::kGravity * 2.0f));
}

TEST_CASE(
    "swarm projectiles retain solid and liquid collision owners without inventing expiry hits",
    "[projectile-impact][enemies]") {
    // Water is met beside a solid hit only (WeaponWallCollide's secondary channel): over water,
    // the lob lands on the bed lying flush under it and splashes.
    const bool water = GENERATE(false, true);
    auto triangles = floor();
    for (auto& surface : triangles) {
        surface.object = 73;
        surface.objectFlags = water ? WorldCollision::kLiquidSurface : WorldObject::kFloor;
    }
    if (water) {
        for (auto bed : floor()) {
            bed.object = 74;
            bed.objectFlags = WorldObject::kFloor;
            triangles.push_back(bed);
        }
    }
    WorldCollision collision;
    collision.build(triangles);
    EnemyMissiles missiles;
    missiles.launch(EnemyMissileKind::bomb(), {0, 4, 0}, {0, 0, 10}, 1, nullptr, 2);
    missiles.update(2, &collision, {});
    const auto hits = missiles.takeHits();
    REQUIRE(hits.size() == 1);
    CHECK(hits.front().worldObject == (water ? 74 : 73));
    CHECK(hits.front().worldContact);
    CHECK(hits.front().liquid == water);
    CHECK(hits.front().sound() == (water ? "S_SPLASH" : "S_LOBBER_BOMB"));
    CHECK(hits.front().effect() == "EXPSMALL");
    CHECK(missiles.takeHits().empty());

    missiles.launch(EnemyMissileKind::bomb(), {0, 4, 0}, {0, 0, 10}, 1, nullptr, 2);
    missiles.update(4, nullptr, {});
    const auto expiry = missiles.takeHits();
    REQUIRE(expiry.size() == 1);
    CHECK(expiry.front().worldObject == -1);
    CHECK_FALSE(expiry.front().liquid);
    CHECK_FALSE(expiry.front().worldContact);
}

TEST_CASE("enemy wall contacts choose their element effect without inventing bolt sounds",
          "[game][enemies][projectile-impact]") {
    WorldCollision collision;
    collision.build({triangle({-20, -10, 10}, {20, -10, 10}, {0, 40, 10}, {0, 0, -1})});
    for (u32 element = 0; element < 5; ++element) {
        EnemyMissiles missiles;
        missiles.launch(EnemyMissileKind::bolt(10, 25, 0.5f, element), {0, 3, 0}, {0, 3, 20}, 1,
                        nullptr, 1);
        std::vector<EnemyMissileHit> hits;
        for (s32 i = 0; i < 30 && hits.empty(); ++i) {
            missiles.update(kStep, &collision, {});
            hits = missiles.takeHits();
        }
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].worldContact);
        CHECK(hits[0].effect() == (element == 0 ? "SPARKS" : element == 1 ? "FIREHIT" : "HITCOL"));
        CHECK(hits[0].sound().empty());
        missiles.update(kStep, &collision, {});
        CHECK(missiles.takeHits().empty());
    }
}

TEST_CASE("fast enemy shots stop at thin walls before reaching sheltered players",
          "[game][enemies][enemy-projectile-contact]") {
    const f32 dt = GENERATE(1.0f / 120, 1.0f / 60, 1.0f / 30, 0.2f);
    WorldCollision collision;
    collision.build({triangle({-20, -10, 1}, {20, -10, 1}, {0, 40, 1}, {0, 0, -1})});
    EnemyMissiles missiles;
    missiles.launch(EnemyMissileKind::bolt(25, 80, 0.2f, 2), {0, 3, 0}, {0, 3, 20}, 1, nullptr, 4);
    const std::array party{playerAt({0, 0, 4})};
    for (s32 frame = 0; frame < 120 && missiles.count() != 0; ++frame) {
        missiles.update(dt, &collision, party);
    }
    const auto hits = missiles.takeHits();
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].player == -1);
    CHECK(hits[0].worldContact);
    CHECK(hits[0].effect() == "HITCOL");
    // Where the sweep met the face, two up on its floor-flagged object (0x800967AC).
    CHECK(hits[0].position.z == Approx(1));
    CHECK(hits[0].position.y == Approx(5).margin(0.1f));
    CHECK(hits[0].direction.z == Approx(1));
    CHECK(missiles.count() == 0);
    missiles.update(dt, &collision, party);
    CHECK(missiles.takeHits().empty());
}

TEST_CASE("enemy projectiles use the first body along their travel and catch descending floor hits",
          "[game][enemies][enemy-projectile-contact]") {
    EnemyMissiles missiles;
    SECTION("nearer body protects the farther player despite reversed party order") {
        const std::array party{playerAt({0, 0, 12}, 0), playerAt({0, 0, 4}, 1)};
        missiles.launch(EnemyMissileKind::bolt(10, 80, 0.2f), {0, 3, 0}, {0, 3, 20}, 1, nullptr, 0);
        missiles.update(0.2f, nullptr, party);
        const auto hits = missiles.takeHits();
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].player == 1);
        CHECK(hits[0].position.z == Approx(2.8f).margin(0.001f));
    }
    SECTION("a coarse descending step cannot skip the floor") {
        WorldCollision collision;
        collision.build(floor());
        missiles.launch(EnemyMissileKind::bolt(10, 80, 0.2f), {0, 4, 0}, {0, -4, 0}, 1, nullptr, 0);
        missiles.update(0.2f, &collision, {});
        const auto hits = missiles.takeHits();
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].worldContact);
        // Met at the face, two up on the floor-flagged ground (0x800967AC).
        CHECK(hits[0].position.y == Approx(2.0f).margin(0.001f));
    }
    SECTION("paused time neither moves a projectile nor applies a contact") {
        const std::array party{playerAt({0, 0, 0})};
        missiles.launch(EnemyMissileKind::arrow(), {0, 3, 0}, {0, 3, 10}, 1, nullptr, 0);
        missiles.update(0, nullptr, party);
        missiles.update(-1, nullptr, party);
        REQUIRE(missiles.count() == 1);
        CHECK(missiles.takeHits().empty());
        CHECK(missiles.missile(0).position == Vec3{0, 3, 0});
    }
}

TEST_CASE("the swarm's missiles meet the world by half their size from the front of every face",
          "[game][enemies][missile-sweep]") {
    // ProcessEffects: WeaponWallCollide(0.5 x radius, oldpos, pos) over every slope, front-only;
    // water only beside a solid hit (the splash, objAlt 0x8009677C).
    const auto fly = [](const WorldCollision& collision, const Vec3& from, const Vec3& aim,
                        std::span<const EnemyView> party = {}) {
        EnemyMissiles missiles;
        missiles.launch(EnemyMissileKind::bolt(10, 25, 0.5f), from, aim, 1, nullptr, 1);
        std::vector<EnemyMissileHit> hits;
        for (s32 i = 0; i < 60 && missiles.count() > 0; ++i) {
            missiles.update(kStep, &collision, party);
            const auto taken = missiles.takeHits();
            hits.insert(hits.end(), taken.begin(), taken.end());
        }
        return hits;
    };
    SECTION("past a wall's back to the player beyond it") {
        WorldCollision collision;
        auto wall = triangle({-20, -10, 5}, {20, -10, 5}, {0, 40, 5}, {0, 0, 1});
        wall.objectFlags = 0x2;
        collision.build({wall});
        const std::array party{playerAt({0, 0, 20})};
        const auto hits = fly(collision, {0, 3, 0}, {0, 3, 20}, party);
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].player == 0);
        CHECK_FALSE(hits[0].worldContact);
    }
    SECTION("a corner a half unit wide of its half-unit path lets it by") {
        WorldCollision collision;
        auto wall = triangle({-20, -10, 5}, {0, -10, 5}, {0, 40, 5}, {0, 0, -1});
        wall.objectFlags = 0x2;
        auto rest = triangle({-20, -10, 5}, {0, 40, 5}, {-20, 40, 5}, {0, 0, -1});
        rest.objectFlags = 0x2;
        collision.build({wall, rest});
        CHECK(fly(collision, {0.3f, 3, 0}, {0.3f, 3, 20}).empty());
        CHECK(fly(collision, {0.2f, 3, 0}, {0.2f, 3, 20}).size() == 1);
    }
    SECTION("down through water onto its bed in one update, with a splash") {
        auto water = floor();
        for (auto& face : water) {
            face.object = 4;
            face.objectFlags = WorldCollision::kLiquidSurface;
            for (auto& vertex : face.vertices) {
                vertex.y = 1;
            }
        }
        auto bed = floor();
        bed.insert(bed.end(), water.begin(), water.end());
        WorldCollision collision;
        collision.build(bed);
        EnemyMissiles missiles;
        missiles.launch(EnemyMissileKind::bolt(10, 80, 0.5f), {0, 4, 0}, {0, -4, 0}, 1, nullptr, 0);
        missiles.update(0.2f, &collision, {});
        const auto hits = missiles.takeHits();
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].worldContact);
        CHECK(hits[0].worldObject == 0);
        CHECK(hits[0].liquid);
        CHECK(hits[0].position.y == Approx(2.0f).margin(0.001f));
    }
}

TEST_CASE("every kind throws what the original's table gives it, from the slot its way uses",
          "[game][enemies]") {
    // Ten kinds share the arrow and the bomb; the small have nothing.
    REQUIRE(enemyMissileOf(13, EnemyMissileKind::kArrow)->damage == 10.0f);
    REQUIRE(enemyMissileOf(13, EnemyMissileKind::kBomb)->burstRadius == 3.0f);
    REQUIRE(enemyMissileOf(4, EnemyMissileKind::kArrow)->speed == 25.0f);
    REQUIRE_FALSE(enemyMissileOf(3, EnemyMissileKind::kArrow).has_value());
    REQUIRE_FALSE(enemyMissileOf(13, 2).has_value());
    // The ghost's and demon's bolt, the sorcerer's and warlock's, the garm's, the worm's three.
    REQUIRE(enemyMissileOf(20, 2)->damage == 15.0f);
    REQUIRE(enemyMissileOf(20, 2)->flags == 0x1);
    REQUIRE(enemyMissileOf(20, 2)->burstRadius == 0.0f);
    REQUIRE(enemyMissileOf(7, 2)->damage == 20.0f);
    REQUIRE(enemyMissileOf(27, 2)->speed == 80.0f);
    REQUIRE(enemyMissileOf(17, 0)->damage == 5.0f);
    REQUIRE(enemyMissileOf(17, 2)->damage == 15.0f);
    REQUIRE_FALSE(enemyMissileOf(17, 3).has_value());
    // The way says the slot.
    REQUIRE(missileSlotOfWay(kSkirmishWay) == EnemyMissileKind::kArrow);
    REQUIRE(missileSlotOfWay(kThrowWay) == EnemyMissileKind::kArrow);
    REQUIRE(missileSlotOfWay(kBombWay) == EnemyMissileKind::kBomb);
    REQUIRE(missileSlotOfWay(26) == EnemyMissileKind::kBomb);
    REQUIRE(missileSlotOfWay(28) == 2);
    REQUIRE(missileSlotOfWay(kChaseWay) == 2);
}

TEST_CASE("the thrower shoots on its wait, the skirmisher keeps its distance, and the suicide "
          "lights its fuse and runs",
          "[game][enemies][mind]") {
    MindSense sense;
    sense.ticks = 2;
    sense.target = 0;
    sense.targetPosition = Vec3{0.0f, 0.0f, 20.0f};
    sense.targetDistance = 20.0f;
    sense.sight = 30.0f;
    sense.recognized = true;
    // The thrower stands, faces, and asks to throw. An explicit AI hold delays requests;
    // the body's firing cadence is tested by EnemyAnimator, not reset in the mind.
    const EnemyMind& thrower = enemyMindOf(kThrowWay);
    REQUIRE(enemyMindOf(kBombWay).name() == "throw");
    MindMemory memory;
    MindIntent intent = thrower.think(memory, sense);
    REQUIRE(intent.pace == 0.0f);
    REQUIRE(intent.throwing);
    REQUIRE(intent.heading == Approx(0.0f));
    memory.fuse = 100;
    intent = thrower.think(memory, sense);
    REQUIRE(memory.fuse == 98);
    s32 waited = 0;
    while (!thrower.think(memory, sense).throwing && waited < 100) {
        ++waited;
    }
    REQUIRE(waited == 49); // the first think counted too
    // Too high above it, or out of sight: no throw.
    sense.targetVertical = 12.0f;
    REQUIRE_FALSE(thrower.think(memory, sense).throwing);
    sense.targetVertical = 0.0f;
    sense.targetDistance = 31.0f;
    REQUIRE_FALSE(thrower.think(memory, sense).throwing);
    // The skirmisher throws from range, backs off within eighteen (six tenths of thirty)
    // facing its player, until beyond twenty-four.
    const EnemyMind& skirmisher = enemyMindOf(kSkirmishWay);
    MindMemory archer;
    sense.targetDistance = 25.0f;
    intent = skirmisher.think(archer, sense);
    REQUIRE(intent.throwing);
    REQUIRE_FALSE(archer.keepingOff);
    sense.targetDistance = 17.0f;
    intent = skirmisher.think(archer, sense);
    REQUIRE(archer.keepingOff);
    REQUIRE_FALSE(intent.throwing);
    REQUIRE(intent.pace == Approx(0.8f));
    REQUIRE(std::abs(intent.heading) == Approx(3.1415927f));
    REQUIRE_FALSE(intent.turn);
    REQUIRE(intent.action == EnemyAction::RunAttack);
    sense.targetDistance = 22.0f;
    REQUIRE(skirmisher.think(archer, sense).pace == Approx(0.8f)); // still backing off
    sense.targetDistance = 25.0f;
    intent = skirmisher.think(archer, sense);
    REQUIRE_FALSE(archer.keepingOff);
    REQUIRE(intent.throwing);
    // The suicide waits until someone is in sight, a second of fuse, then runs and blows up.
    const EnemyMind& suicide = enemyMindOf(kSuicideWay);
    MindMemory bomber;
    MindSense alone;
    alone.ticks = 2;
    intent = suicide.think(bomber, alone);
    REQUIRE(bomber.mode == 0);
    REQUIRE(intent.pace == 0.0f);
    sense.targetDistance = 20.0f;
    intent = suicide.think(bomber, sense);
    REQUIRE(bomber.mode == 1);
    REQUIRE(bomber.fuse == 60);
    for (s32 i = 0; i < 29; ++i) {
        intent = suicide.think(bomber, sense);
    }
    REQUIRE(bomber.mode == 1);
    REQUIRE(intent.action == EnemyAction::Ready);
    intent = suicide.think(bomber, sense);
    REQUIRE(intent.action == EnemyAction::ReadyToWalk); // the fuse lit
    sense.action = EnemyAction::ReadyToWalk;
    intent = suicide.think(bomber, sense);
    REQUIRE(bomber.mode == 1);
    CHECK(bomber.counter == 0);
    CHECK(intent.pace == 0.0f);
    CHECK_FALSE(intent.yell);
    // move_logic18 waits for RUN, not its stationary wind-up.
    sense.action = EnemyAction::Run;
    intent = suicide.think(bomber, sense);
    REQUIRE(bomber.mode == 2);
    CHECK(intent.yell); // it cries out as the run starts, once
    intent = suicide.think(bomber, sense);
    CHECK_FALSE(intent.yell);
    REQUIRE(intent.pace == Approx(1.5f));
    REQUIRE(intent.action == EnemyAction::Run);
    REQUIRE_FALSE(intent.explode);
    sense.contact = 0;
    REQUIRE(suicide.think(bomber, sense).explode);
    sense.contact = -1;
    for (s32 i = 0; i < 118; ++i) {
        intent = suicide.think(bomber, sense);
    }
    REQUIRE(intent.explode); // four seconds of running
}

TEST_CASE("a zombie archer shoots the player it sees, a bomber lobs, and a suicide blows up "
          "against them",
          "[game][enemies][assets]") {
    const std::filesystem::path root =
        test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(floor());
    Enemies enemies;
    EnemyScales scales;
    scales.damage = 0.5f;
    enemies.open(device, root, &collision, 13, scales, 5);
    REQUIRE(enemies.loadKind(13));
    EnemyMissiles missiles;
    // The archer: placed at strength four with the skirmisher's way, as the levels place
    // them, the archer's body and a second-tier's health.
    EnemySpawn spawn;
    spawn.kind = 13;
    spawn.tier = kArcherStrength;
    spawn.algorithm = kSkirmishWay;
    spawn.placed = true;
    spawn.position = Vec3{0.0f, 0.0f, 0.0f};
    spawn.throwInterval = 1.5f;
    const auto archer = enemies.spawn(spawn, {});
    REQUIRE(archer.has_value());
    REQUIRE(enemies.variantOf(*archer) == kArcherStrength);
    REQUIRE(enemies.tierOf(*archer) == 2);
    REQUIRE(enemies.algorithmOf(*archer) == kSkirmishWay);
    REQUIRE(enemies.healthOf(*archer) == Approx(30.0f * 0.333f * 2.0f));
    REQUIRE(enemies.animatorOf(*archer)->has(EnemyAction::Throw));
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 25.0f})};
    s32 until = 0;
    while (missiles.count() == 0 && until < 300) {
        enemies.update(kTicks, kStep, party, {}, &missiles, 1.0f);
        ++until;
    }
    REQUIRE(missiles.count() == 1);
    REQUIRE(missiles.missile(0).shooter == *archer);
    REQUIRE(missiles.missile(0).kind.burstRadius == 0.0f);
    REQUIRE(missiles.missile(0).velocity.z > 20.0f);
    // The arrow twangs as it goes, from the archer's middle.
    const auto shots = enemies.takeCues();
    REQUIRE(shots.size() == 1);
    CHECK(shots[0].kind == EnemyCue::Kind::Arrow);
    CHECK(shots[0].enemyKind == 13);
    CHECK(shots[0].position.y > 0.0f);
    REQUIRE(enemies.positionOf(*archer) == Vec3{0.0f, 0.0f, 0.0f}); // it stood to shoot
    std::vector<EnemyMissileHit> hits;
    for (s32 i = 0; i < 120 && hits.empty(); ++i) {
        missiles.update(kStep, &collision, party);
        hits = missiles.takeHits();
    }
    REQUIRE(hits.size() == 1);
    REQUIRE(hits[0].player == 0);
    // A player close by is backed away from, the archer still facing them.
    const std::vector<EnemyView> close{playerAt(Vec3{0.0f, 0.0f, 10.0f})};
    for (s32 i = 0; i < 60; ++i) {
        enemies.update(kTicks, kStep, close, {}, &missiles, 1.0f);
    }
    REQUIRE(enemies.positionOf(*archer).z < -1.0f);
    REQUIRE(std::abs(enemies.yawOf(*archer)) < 0.5f);
    // The bomber lobs; given no way, its strength gives it the lobber's.
    spawn.tier = kBomberStrength;
    spawn.algorithm = 0;
    SECTION("stationary bomber") {}
    SECTION("retreating bomber uses the archer movement with bomb ammunition") {
        spawn.algorithm = kSkirmishBombWay;
    }
    spawn.position = Vec3{30.0f, 0.0f, 0.0f};
    const auto bomber = enemies.spawn(spawn, {});
    REQUIRE(bomber.has_value());
    REQUIRE(enemies.algorithmOf(*bomber) ==
            (spawn.algorithm == kSkirmishBombWay ? kSkirmishBombWay : kBombWay));
    missiles.clear();
    const std::vector<EnemyView> afar{playerAt(Vec3{30.0f, 0.0f, 25.0f})};
    for (s32 i = 0; i < 300 && missiles.count() == 0; ++i) {
        enemies.update(kTicks, kStep, afar, {}, &missiles, 1.0f);
    }
    bool lobbed = false;
    for (usize m = 0; m < missiles.count(); ++m) {
        lobbed = lobbed || (missiles.missile(m).shooter == *bomber &&
                            missiles.missile(m).kind.burstRadius > 0.0f);
    }
    REQUIRE(lobbed);
    // The suicide: a first-tier body, a fuse, a run, and a blast of fifty at the level's
    // half, dead of it.
    spawn.tier = kSuicideStrength;
    spawn.algorithm = 0;
    spawn.position = Vec3{-30.0f, 0.0f, 0.0f};
    const auto suicide = enemies.spawn(spawn, {});
    REQUIRE(suicide.has_value());
    REQUIRE(enemies.tierOf(*suicide) == 1);
    REQUIRE(enemies.algorithmOf(*suicide) == kSuicideWay);
    const std::vector<EnemyView> near{playerAt(Vec3{-30.0f, 0.0f, 12.0f})};
    std::vector<EnemyBurst> bursts;
    s32 yells = 0;
    enemies.takeFeedback();
    for (s32 i = 0; i < 600 && bursts.empty(); ++i) {
        enemies.update(kTicks, kStep, near, {}, &missiles, 1.0f);
        bursts = enemies.takeBursts();
        for (const EnemyCue& cue : enemies.takeCues()) {
            yells += cue.kind == EnemyCue::Kind::Yell ? 1 : 0;
        }
    }
    REQUIRE(bursts.size() == 1);
    REQUIRE(bursts[0].enemy == *suicide);
    REQUIRE(bursts[0].damage == 25.0f);
    REQUIRE(bursts[0].position.z > 5.0f); // it ran most of the way
    REQUIRE_FALSE(enemies.alive(*suicide));
    CHECK(yells == 1);
    // Its own fuse lets the yell run on, and it dies without a cry or a burst of blood.
    CHECK_FALSE(bursts[0].silencesYell);
    CHECK(enemies.takeFeedback().empty());
    // Shot down before it gets there, it goes up all the same, once (enemy_dies).
    spawn.position = Vec3{30.0f, 0.0f, 0.0f};
    const auto shot = enemies.spawn(spawn, {});
    REQUIRE(shot.has_value());
    EnemyHit slay;
    slay.damage = 100.0f;
    slay.player = 0;
    enemies.hurt(*shot, slay);
    bursts = enemies.takeBursts();
    REQUIRE(bursts.size() == 1);
    REQUIRE(bursts[0].enemy == *shot);
    REQUIRE(bursts[0].damage == 25.0f);
    CHECK(bursts[0].silencesYell);
    CHECK(enemies.takeFeedback().size() == 1);
    enemies.hurt(*shot, slay);
    for (s32 i = 0; i < 30; ++i) {
        enemies.update(kTicks, kStep, near, {}, &missiles, 1.0f);
    }
    REQUIRE(enemies.takeBursts().empty());
}

TEST_CASE("Battleground skeleton archers release arrows at a visible player",
          "[game][enemies][assets][battle-archer]") {
    const auto root =
        test::assetOrSkip("MONSTERS/SKE/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(floor());
    Enemies enemies;
    enemies.open(device, root, &collision, 19, {}, 5);
    REQUIRE(enemies.loadKind(19));
    EnemySpawn spawn;
    spawn.kind = 19;
    spawn.tier = kArcherStrength;
    spawn.algorithm = GENERATE(kSkirmishWay, kThrowWay);
    spawn.placed = true;
    const auto archer = enemies.spawn(spawn, {});
    REQUIRE(archer.has_value());
    REQUIRE(enemies.animatorOf(*archer)->has(EnemyAction::Throw));
    EnemyMissiles missiles;
    const std::vector<EnemyView> party{playerAt(Vec3{0, 0, 25})};
    for (s32 frame = 0; frame < 300 && missiles.count() == 0; ++frame) {
        enemies.update(kTicks, kStep, party, {}, &missiles, 1.0f);
    }
    CAPTURE(enemies.algorithmOf(*archer), enemies.animatorOf(*archer)->action());
    REQUIRE(missiles.count() > 0);
    missiles.clear();
    const std::vector<EnemyView> close{playerAt(Vec3{0, 0, 4})};
    for (s32 frame = 0; frame < 300 && missiles.count() == 0; ++frame) {
        enemies.update(kTicks, kStep, close, {}, &missiles, 1.0f);
    }
    CHECK(missiles.count() > 0);
}

TEST_CASE("a strength-three demon casts its own fireball from afar and fights hand to hand",
          "[game][enemies][assets]") {
    const std::filesystem::path root =
        test::assetOrSkip("MONSTERS/DEM/ANIM.PS2").parent_path().parent_path().parent_path();
    constexpr s32 kDemonKind = 2;
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(floor());
    Enemies enemies;
    enemies.open(device, root, &collision, 13, {}, 5);
    REQUIRE(enemies.loadKind(kDemonKind));
    EnemySpawn spawn;
    spawn.kind = kDemonKind;
    spawn.tier = 3;
    spawn.algorithm = 0; // unset: a third-strength caster casts
    spawn.placed = true;
    const auto demon = enemies.spawn(spawn, {});
    REQUIRE(demon.has_value());
    REQUIRE(enemies.algorithmOf(*demon) == kCastWay);
    EnemyMissiles missiles;
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 20.0f})};
    for (s32 i = 0; i < 300 && missiles.count() == 0; ++i) {
        enemies.update(kTicks, kStep, party, {}, &missiles, 1.0f);
    }
    REQUIRE(missiles.count() == 1);
    const EnemyMissile& ball = missiles.missile(0);
    CHECK(ball.shooter == *demon);
    CHECK(ball.kind.damage == 15.0f); // the demon's bolt, the third slot
    REQUIRE(ball.model != nullptr);   // DEM_FBALL
    CHECK(ball.velocity.z > 0.0f);
    CHECK(enemies.takeBlows().empty());
}

TEST_CASE("a range-keeping sorcerer backs off, then casts its own bolt, and only ahead of it",
          "[game][enemies][assets]") {
    const std::filesystem::path root =
        test::assetOrSkip("MONSTERS/SOR/ANIM.PS2").parent_path().parent_path().parent_path();
    constexpr s32 kSorcererKind = 7;
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(floor());
    Enemies enemies;
    enemies.open(device, root, &collision, 13, {}, 5);
    REQUIRE(enemies.loadKind(kSorcererKind));
    EnemySpawn spawn;
    spawn.kind = kSorcererKind;
    spawn.tier = 3;
    spawn.algorithm = kRangeCastWay;
    spawn.placed = true;
    const auto sorcerer = enemies.spawn(spawn, {});
    REQUIRE(sorcerer.has_value());
    // Too close: it backs away from the player before it casts.
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 7.0f})};
    EnemyMissiles missiles;
    for (s32 i = 0; i < 300 && missiles.count() == 0; ++i) {
        enemies.update(kTicks, kStep, party, {}, &missiles, 1.0f);
    }
    REQUIRE(missiles.count() == 1);
    CHECK(enemies.positionOf(*sorcerer).z < -1.0f);
    const EnemyMissile& bolt = missiles.missile(0);
    CHECK(bolt.shooter == *sorcerer);
    CHECK(bolt.kind.damage == 20.0f); // the sorcerer's own, the third slot
    REQUIRE(bolt.model != nullptr);   // SOR_FBALL
    CHECK(enemies.takeBlows().empty());
}

TEST_CASE("invisibility does not make an enemy arrow pass through its victim",
          "[game][items][enemies]") {
    EnemyMissiles missiles;
    auto victim = playerAt({0, 0, 10});
    victim.invisible = true;
    std::vector<EnemyView> party{victim};
    missiles.launch(EnemyMissileKind::arrow(), {0, 3, 0}, {0, 3, 10}, 1, nullptr, 2);
    for (s32 tick = 0; tick < 30; ++tick) {
        missiles.update(kStep, nullptr, party);
    }
    const auto hits = missiles.takeHits();
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].player == 0);
}

TEST_CASE("the swarm's shots and lobs are aimed as the original aims them, never leading",
          "[game][enemies][enemy-aim]") {
    // An arrow at twenty: a fixed pace along the ground, rising so as to fall on a point
    // three and a half under the aim under its weight of thirty.
    const Vec3 arrow =
        EnemyMissiles::heading(EnemyMissileKind::arrow(), {0, 0, 0}, {0, 0, 20}, 25.0f, 0.0f);
    CHECK(arrow.x == Approx(0.0f));
    CHECK(arrow.z == Approx(1.0f));
    CHECK(arrow.y == Approx(0.5f * 30.0f * 20.0f / 625.0f - 3.5f / 20.0f));
    // A lob aims five and a half under, and an error lifts or drops it.
    const Vec3 lob =
        EnemyMissiles::heading(EnemyMissileKind::bomb(), {0, 0, 0}, {0, 0, 20}, 20.0f, 2.0f);
    CHECK(lob.y == Approx(0.5f * 35.0f * 20.0f / 400.0f + (2.0f - 5.5f) / 20.0f));
    // A bolt goes straight, but never downward.
    const EnemyMissileKind bolt = *enemyMissileOf(7, EnemyMissileKind::kBolt);
    const Vec3 up = EnemyMissiles::heading(bolt, {0, 0, 0}, {0, 3, 4}, 20.0f, 0.0f);
    CHECK(glm::length(up) == Approx(1.0f));
    CHECK(up.y == Approx(0.6f));
    CHECK(EnemyMissiles::heading(bolt, {0, 4, 0}, {0, 0, 3}, 20.0f, 0.0f).y == 0.0f);

    // It leaves three ahead of the kind's launch point, faced within an eighth of a turn.
    EnemyMissiles missiles;
    EnemyMissileLaunch launch;
    launch.body = Vec3{0.0f, 3.0f, 0.0f};
    launch.target = Vec3{0.0f, 3.0f, 20.0f};
    launch.point = enemyLaunchPointOf(4, EnemyMissileKind::kArrow);
    REQUIRE(missiles.launch(EnemyMissileKind::arrow(), launch));
    const EnemyMissile& shot = missiles.missile(0);
    const Vec3 way =
        EnemyMissiles::heading(EnemyMissileKind::arrow(), launch.body, launch.target, 25.0f, 0.0f);
    CHECK(shot.position.x == Approx(0.0f));
    CHECK(shot.position.y == Approx(3.0f + 1.5f + 3.0f * way.y));
    CHECK(shot.position.z == Approx(3.0f));
    CHECK(shot.velocity.z == Approx(25.0f));
    launch.facing = 1.0f; // more than an eighth of a turn off
    CHECK_FALSE(missiles.launch(EnemyMissileKind::arrow(), launch));
    launch.facing = 0.7f; // within it
    CHECK(missiles.launch(EnemyMissileKind::arrow(), launch));
    // A wall between the body and where it would leave keeps it in hand.
    WorldCollision wall;
    wall.build({triangle({-20, -10, 1.5f}, {20, -10, 1.5f}, {0, 40, 1.5f}, {0, 0, -1})});
    launch.facing = 0.0f;
    CHECK_FALSE(missiles.launch(EnemyMissileKind::arrow(), launch, &wall));
    CHECK(missiles.count() == 2);

    // The level's aim strays a lob up or down by up to two and a half times itself.
    launch.aimError = 1.0f;
    launch.point = enemyLaunchPointOf(4, EnemyMissileKind::kBomb);
    f32 lowest = 100.0f;
    f32 highest = -100.0f;
    for (s32 i = 0; i < 64; ++i) {
        EnemyMissiles lobs(static_cast<u32>(i));
        REQUIRE(lobs.launch(EnemyMissileKind::bomb(), launch));
        lowest = std::min(lowest, lobs.missile(0).velocity.y);
        highest = std::max(highest, lobs.missile(0).velocity.y);
    }
    const f32 plain =
        EnemyMissiles::heading(EnemyMissileKind::bomb(), launch.body, launch.target, 20.0f, 0.0f)
            .y *
        20.0f;
    CHECK(lowest < plain);
    CHECK(highest > plain);
    CHECK(highest - lowest <= EnemyMissiles::kAimSpread + 0.01f);
}

TEST_CASE("the kinds' launch points and the flags their hits carry follow the original's table",
          "[game][enemies][enemy-aim]") {
    CHECK(enemyLaunchPointOf(1, EnemyMissileKind::kArrow).height == 2.5f);
    CHECK(enemyLaunchPointOf(1, EnemyMissileKind::kBomb).height == 2.5f);
    CHECK(enemyLaunchPointOf(2, EnemyMissileKind::kBolt).height == 0.0f);
    CHECK(enemyLaunchPointOf(4, EnemyMissileKind::kArrow).height == 1.5f);
    CHECK(enemyLaunchPointOf(13, EnemyMissileKind::kArrow).height == 1.0f);
    CHECK(enemyLaunchPointOf(7, EnemyMissileKind::kBolt).height == 1.5f);
    CHECK(enemyLaunchPointOf(24, EnemyMissileKind::kBolt).height == 1.5f);
    CHECK(enemyLaunchPointOf(14, EnemyMissileKind::kBolt).height == 1.0f);
    CHECK(enemyLaunchPointOf(14, EnemyMissileKind::kArrow).height == 1.5f);
    CHECK(enemyLaunchPointOf(17, EnemyMissileKind::kBolt).height == 2.0f);
    CHECK(enemyLaunchPointOf(17, EnemyMissileKind::kBolt).shift == 2.0f);
    CHECK(enemyLaunchPointOf(23, EnemyMissileKind::kArrow).height == 0.0f);
    CHECK(enemyLaunchPointOf(23, EnemyMissileKind::kBomb).shift == -2.5f);
    CHECK(enemyLaunchPointOf(27, EnemyMissileKind::kBolt).height == 0.0f);
    // An arrow's hit is heard as an arrow, a bolt's as a bolt; a lob knocks back.
    CHECK(EnemyMissileKind::arrow().hitFlags() == EnemyMissileKind::kArrowHit);
    CHECK(enemyMissileOf(20, 2)->hitFlags() == (0x1 | EnemyMissileKind::kBoltHit));
    CHECK(EnemyMissileKind::bomb().hitFlags() == EnemyMissileKind::kKnockBack);
    // Weights: the arrow thirty, the bomb thirty-five, the bolts one, the garm's none.
    CHECK(EnemyMissileKind::arrow().weight == 30.0f);
    CHECK(EnemyMissileKind::bomb().weight == 35.0f);
    CHECK(enemyMissileOf(7, 2)->weight == 1.0f);
    CHECK(enemyMissileOf(27, 2)->weight == 0.0f);
    CHECK(enemyMissileOf(17, 1)->slot == EnemyMissileKind::kBomb);
}

TEST_CASE("a lob's burst grows as its harm fades, reaching each player once and the swarm",
          "[game][enemies][enemy-burst]") {
    EnemyMissiles missiles;
    // Struck directly, player 0 is spared the burst; player 1 stands two and a half out,
    // player 2 far away.
    const std::array party{playerAt({0, -3, 0}, 0), playerAt({2.5f, -3, 0}, 1),
                           playerAt({20, -3, 0}, 2)};
    missiles.burst({0, 0, 0}, 3.0f, 10.0f, EnemyMissileKind::kKnockBack, 1.0f, 0);
    CHECK(missiles.burstCount() == 1);
    // The burst under way is the lob's, in its first stage.
    REQUIRE(missiles.bursts().size() == 1);
    CHECK(missiles.bursts().front().blast.flags == EnemyMissileKind::kKnockBack);
    CHECK(missiles.bursts().front().stage == 0);
    std::vector<PointLight> lights;
    missiles.lights(lights);
    REQUIRE(lights.size() == 1);
    CHECK(lights[0].radius == EnemyMissiles::kBombLightRadius);
    CHECK(lights[0].color.x > 0.0f);
    CHECK(lights[0].color.y == 0.0f);
    // One of the swarm a unit off is reached at once; one far off never.
    const std::array swarm{MissileTarget{7, {1, 0, 0}, 0.5f, 4.0f},
                           MissileTarget{8, {30, 0, 0}, 0.5f, 4.0f}};
    std::vector<EnemyMissileHit> hits;
    for (s32 frame = 0; frame < 40; ++frame) {
        missiles.update(kStep, nullptr, party, swarm);
        const auto taken = missiles.takeHits();
        hits.insert(hits.end(), taken.begin(), taken.end());
    }
    CHECK(missiles.burstCount() == 0);
    s32 struck = 0;
    s32 reached = 0;
    for (const EnemyMissileHit& hit : hits) {
        REQUIRE(hit.fromBurst);
        CHECK(hit.burstRadius == 0.0f);
        if (hit.player < 0) {
            ++struck;
            CHECK(hit.target == 7);
            CHECK(hit.damage == Approx(10.0f * 1.5f * (1.0f - 0.33f)));
            CHECK(hit.direction.x == Approx(1.0f));
            continue;
        }
        ++reached;
        CHECK(hit.player == 1);
        // Reached as the burst grew past it, with less than its first harm, pushed a quarter.
        CHECK(hit.damage < 10.0f);
        CHECK(hit.damage > 0.0f);
        CHECK(hit.direction.x == Approx(EnemyMissiles::kBurstPush));
        CHECK(hit.direction.y == 0.0f);
    }
    CHECK(struck == 1);
    CHECK(reached == 1);
    // A weak burst only hurts: under five its knock goes.
    missiles.burst({0, 0, 0}, 3.0f, 3.0f, EnemyMissileKind::kKnockBack, 1.0f, -1);
    missiles.update(kStep, nullptr, std::array{playerAt({0.5f, -3, 0}, 3)});
    for (const EnemyMissileHit& hit : missiles.takeHits()) {
        CHECK((hit.flags & EnemyMissileKind::kKnockBack) == 0);
    }
}

TEST_CASE("the swarm's shots and bursts meet a character by its whole width",
          "[game][enemies][enemy-burst][player-width]") {
    SECTION("a shot passing beside it") {
        // MissileCollidePlayer widens the shot's 0.5 by col_radius: 1.8 aside is struck, 2.1
        // is not.
        const f32 aside = GENERATE(1.8f, 2.1f);
        CAPTURE(aside);
        EnemyMissiles missiles;
        const std::array party{characterAt({aside, 0, 20})};
        missiles.launch(EnemyMissileKind::arrow(), {0, 4, 0}, {0, 3, 20}, 1, nullptr, 2);
        std::vector<EnemyMissileHit> hits;
        for (s32 frame = 0; frame < 60 && hits.empty(); ++frame) {
            missiles.update(kStep, nullptr, party);
            hits = missiles.takeHits();
        }
        if (aside < 2.0f) {
            REQUIRE(hits.size() == 1);
            CHECK(hits[0].player == 0);
            CHECK(hits[0].shooter == 2);
        } else {
            CHECK(hits.empty());
        }
    }
    SECTION("a lob's burst") {
        // The burst's ring reaches its whole 3 and then col_radius more: 4.2 across is
        // reached, 4.6 is not.
        const f32 across = GENERATE(4.2f, 4.6f);
        CAPTURE(across);
        EnemyMissiles missiles;
        const std::array party{characterAt({across, -3, 0})};
        missiles.burst({0, 0, 0}, 3.0f, 10.0f, EnemyMissileKind::kKnockBack, 1.0f, -1);
        s32 reached = 0;
        for (s32 frame = 0; frame < 40; ++frame) {
            missiles.update(kStep, nullptr, party);
            for (const EnemyMissileHit& hit : missiles.takeHits()) {
                CHECK(hit.player == 0);
                ++reached;
            }
        }
        CHECK(missiles.burstCount() == 0);
        // So faint at its edge that it holds nobody off, it may reach a player more than once.
        if (across < 4.5f) {
            CHECK(reached > 0);
        } else {
            CHECK(reached == 0);
        }
    }
}

TEST_CASE("only a lob in flight lights its way", "[game][enemies][enemy-burst]") {
    EnemyMissiles missiles;
    missiles.launch(EnemyMissileKind::arrow(), {0, 3, 0}, {0, 3, 20}, 1, nullptr, 0);
    std::vector<PointLight> lights;
    missiles.lights(lights);
    CHECK(lights.empty());
    missiles.launch(EnemyMissileKind::bomb(), {0, 3, 0}, {0, 0, 20}, 1, nullptr, 0);
    missiles.lights(lights);
    REQUIRE(lights.size() == 1);
    CHECK(lights[0].position == missiles.missile(1).position);
    missiles.clear();
    lights.clear();
    missiles.lights(lights);
    CHECK(lights.empty());
}

TEST_CASE("a gas blast hangs over its stages, hurting players every half second and the swarm "
          "once a stage",
          "[game][enemies][enemy-burst]") {
    EnemyMissiles missiles;
    EnemyBlast gas;
    gas.position = Vec3{0, 0, 0};
    gas.radius = 7.5f;
    gas.damage = 25.0f;
    gas.flags = EnemyBlast::kGas;
    gas.stages = {2.0f / 3.0f, 2.0f};
    missiles.blast(gas);
    std::vector<PointLight> lights;
    missiles.lights(lights);
    CHECK(lights.empty()); // unlit, unlike a lob's
    const std::array party{playerAt({1, -3, 0}, 0)};
    const std::array swarm{MissileTarget{3, {1, 0, 1}, 1.0f, 4.0f}};
    s32 playerHits = 0;
    s32 swarmHits = 0;
    f32 elapsed = 0.0f;
    std::vector<f32> swarmTimes;
    while (missiles.burstCount() > 0 && elapsed < 5.0f) {
        missiles.update(kStep, nullptr, party, swarm);
        elapsed += kStep;
        for (const EnemyMissileHit& hit : missiles.takeHits()) {
            CHECK((hit.flags & EnemyBlast::kGas) != 0);
            if (hit.player == 0) {
                ++playerHits;
            } else if (hit.target == 3) {
                ++swarmHits;
                swarmTimes.push_back(elapsed);
            }
        }
    }
    CHECK(elapsed == Approx(2.0f / 3.0f + 2.0f).margin(2 * kStep));
    // Harmful for two thirds of each stage: a hit every half second while it is.
    CHECK(playerHits >= 3);
    CHECK(playerHits <= 5);
    // The swarm once in each stage, a second apart at least.
    REQUIRE(swarmHits == 2);
    CHECK(swarmTimes[1] - swarmTimes[0] >= effect_fade::kSpreadLeast - kStep);
}

TEST_CASE("a blast does not reach a player sheltered by a wall past ten units",
          "[game][enemies][enemy-burst]") {
    WorldCollision wall;
    wall.build({triangle({-20, -10, 5}, {20, -10, 5}, {0, 40, 5}, {0, 0, -1})});
    for (const f32 z : {11.0f, 4.0f}) {
        EnemyMissiles missiles;
        EnemyBlast blast;
        blast.radius = 20.0f;
        blast.damage = 50.0f;
        blast.stages = {1.0f};
        missiles.blast(blast);
        const std::array party{playerAt({0, -3, z}, 0)};
        s32 hits = 0;
        for (s32 frame = 0; frame < 40; ++frame) {
            missiles.update(kStep, &wall, party);
            hits += static_cast<s32>(missiles.takeHits().size());
        }
        CHECK(hits == (z > 10.0f ? 0 : 1));
    }
}

TEST_CASE("the level's items stop the swarm's missiles, and one in the way keeps a throw in hand",
          "[game][enemies][enemy-missile-items]") {
    Obstacle chest;
    chest.centre = Vec3{0, 0, 10};
    chest.halfAcross = 1.0f;
    chest.halfAlong = 1.0f;
    chest.height = 6.0f;
    const std::array items{MissileStop::of(chest)};
    const std::array party{playerAt({0, 0, 20})};
    EnemyMissiles missiles;
    missiles.launch(EnemyMissileKind::bolt(10, 25, 0.3f), {0, 3, 0}, {0, 3, 20}, 1, nullptr, 0);
    std::vector<EnemyMissileHit> hits;
    for (s32 frame = 0; frame < 60 && hits.empty(); ++frame) {
        missiles.update(kStep, nullptr, party, {}, items);
        hits = missiles.takeHits();
    }
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].player == -1);
    CHECK(hits[0].worldContact);
    CHECK(hits[0].effect() == "SPARKS");
    CHECK(hits[0].position.z < 9.0f);
    // An open gate, a broken barrel: not solid, not in the way.
    Obstacle open = chest;
    open.solid = false;
    missiles.launch(EnemyMissileKind::bolt(10, 25, 0.3f), {0, 3, 0}, {0, 3, 20}, 1, nullptr, 0);
    hits.clear();
    for (s32 frame = 0; frame < 60 && hits.empty(); ++frame) {
        missiles.update(kStep, nullptr, party, {}, std::array{MissileStop::of(open)});
        hits = missiles.takeHits();
    }
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].player == 0);
    // An item where the throw would leave from: nothing goes.
    EnemyMissileLaunch launch;
    launch.body = Vec3{0, 3, 8};
    launch.target = Vec3{0, 3, 20};
    CHECK_FALSE(missiles.launch(EnemyMissileKind::arrow(), launch, nullptr, std::array{chest}));
    CHECK(missiles.launch(EnemyMissileKind::arrow(), launch, nullptr, {}));
}

TEST_CASE("a throw leaves past a fence only bodies meet, and the walls a missile meets keep it "
          "in hand",
          "[game][enemies][enemy-launch-walls]") {
    // EnemyStartMissile clears the way to where the missile starts with WeaponWallCollide, the
    // query it flies by: a body fence one unit ahead lets it go, and it flies on to the player;
    // a wall, or a steep face flagged as floor alone, keeps it in hand.
    const std::array party{playerAt({0, 0, 20})};
    EnemyMissileLaunch launch;
    launch.body = Vec3{0, 3, 0};
    launch.target = Vec3{0, 3, 20};
    for (const u32 flags : {WorldObject::kBodyFence, WorldObject::kPrelit, WorldObject::kFloor}) {
        CAPTURE(flags);
        auto fence = triangle({-20, -10, 1}, {20, -10, 1}, {0, 40, 1}, {0, 0, -1});
        fence.objectFlags = flags;
        WorldCollision collision;
        collision.build({fence});
        EnemyMissiles missiles;
        const bool thrown = missiles.launch(EnemyMissileKind::arrow(), launch, &collision);
        CHECK(thrown == (flags == WorldObject::kBodyFence));
        std::vector<EnemyMissileHit> hits;
        for (s32 frame = 0; frame < 60 && thrown && hits.empty(); ++frame) {
            missiles.update(kStep, &collision, party);
            hits = missiles.takeHits();
        }
        CHECK(hits.size() == (thrown ? 1U : 0U));
        CHECK(
            std::ranges::all_of(hits, [](const EnemyMissileHit& hit) { return hit.player == 0; }));
    }
}

TEST_CASE("a throw is cleared by the sweep the missile flies by, at its full size",
          "[game][enemies][enemy-launch-walls][missile-sweep]") {
    // EnemyStartMissile's WeaponWallCollide (0x8002FFE0) at the missile's full radius, every
    // slope, front-only: a face met from its back keeps nothing in hand; a ceiling or floor
    // the way heads into, within the missile's size of where it starts, does.
    EnemyMissileLaunch launch;
    launch.body = Vec3{0, 3, 0};
    launch.target = Vec3{0, 3, 20};
    auto back = triangle({-20, -10, 1}, {20, -10, 1}, {0, 40, 1}, {0, 0, 1});
    back.objectFlags = 0x2;
    WorldCollision collision;
    collision.build({back});
    EnemyMissiles missiles;
    REQUIRE(missiles.launch(EnemyMissileKind::arrow(), launch, &collision));
    const Vec3 start = missiles.missile(0).position;
    const bool rising = missiles.missile(0).velocity.y > 0;
    missiles.clear();
    const f32 side = rising ? 1.0f : -1.0f;
    for (const f32 gap : {0.3f, 3.0f}) {
        CAPTURE(gap, rising);
        const f32 y = start.y + side * gap;
        auto face = triangle({-20, y, -20}, {0, y, 40}, {20, y, -20}, {0, -side, 0});
        face.objectFlags = 0x2;
        collision.build({face});
        CHECK(missiles.launch(EnemyMissileKind::arrow(), launch, &collision) == (gap > 1));
        missiles.clear();
    }
}

TEST_CASE("reflecting armour sends a missile back, harmless to its wearer, onto the swarm",
          "[game][enemies][enemy-reflect]") {
    EnemyMissiles missiles;
    auto shielded = playerAt({0, 0, 10});
    shielded.reflects = true;
    const std::array party{shielded};
    // The thrower stands behind where the shot came from.
    const std::array swarm{MissileTarget{4, {0, 0, -5}, 1.0f, 6.0f}};
    missiles.launch(EnemyMissileKind::bolt(20, 25, 0.3f), {0, 3, 0}, {0, 3, 20}, 1, nullptr, 2);
    std::vector<EnemyMissileHit> hits;
    bool turned = false;
    for (s32 frame = 0; frame < 120 && missiles.count() > 0; ++frame) {
        missiles.update(kStep, nullptr, party, swarm);
        if (missiles.count() > 0 && missiles.missile(0).reflected) {
            turned = true;
            CHECK(missiles.missile(0).velocity.z < 0.0f);
            CHECK(missiles.missile(0).kind.damage == EnemyMissiles::kReflectedMost);
            CHECK(missiles.missile(0).secondsLeft < EnemyMissiles::kLife - 1.0f);
        }
        const auto taken = missiles.takeHits();
        hits.insert(hits.end(), taken.begin(), taken.end());
    }
    REQUIRE(turned);
    REQUIRE(hits.size() == 2);
    CHECK(hits[0].ricochet);
    CHECK(hits[0].player == -1);
    CHECK(hits[1].target == 4); // back onto the swarm
    CHECK(hits[1].player == -1);
    CHECK(hits[1].damage == EnemyMissiles::kReflectedMost);
    // The ricochet is heard at most once a second.
    missiles.launch(EnemyMissileKind::bolt(20, 25, 0.3f), {0, 3, 0}, {0, 3, 20}, 1, nullptr, 2);
    s32 rings = 0;
    for (s32 frame = 0; frame < 20; ++frame) {
        missiles.update(kStep, nullptr, party);
        for (const EnemyMissileHit& hit : missiles.takeHits()) {
            rings += hit.ricochet ? 1 : 0;
        }
    }
    CHECK(rings == 0);
}

TEST_CASE("a blast passes one of the swarm its world wait holds and carries its fade for one it "
          "strikes",
          "[game][enemies][enemy-burst][hit-wait]") {
    // ProcessEffects' enemy pass (0x80095BB4-0x80095CCC): the scan passes a body while its
    // fxhittime[0] runs, and on a hit over two the body's owner sets it to the blast's fade,
    // max(1, left + 1/15). A great one keeps the blast's own key (fn_80037ED0) instead.
    EnemyMissiles missiles;
    missiles.burst({0, 0, 0}, 3.0f, 10.0f, 0, 1.0f, -1);
    MissileTarget free{7, {1, 0, 0}, 0.5f, 4.0f};
    free.sharesWorldWait = true;
    MissileTarget held = free;
    held.id = 8;
    held.base = {-1, 0, 0};
    held.worldHeld = true;
    const MissileTarget great{3009, {0, 0, 1}, 0.5f, 4.0f};
    const std::array swarm{free, held, great};
    std::vector<f32> holds;
    s32 greatHits = 0;
    for (s32 frame = 0; frame < 40; ++frame) {
        missiles.update(kStep, nullptr, {}, swarm);
        for (const EnemyMissileHit& hit : missiles.takeHits()) {
            CHECK(hit.target != held.id);
            if (hit.target == free.id) {
                holds.push_back(hit.hold);
            } else if (hit.target == great.id) {
                ++greatHits;
                CHECK(hit.hold == 0.0f);
            }
        }
        if (frame == 0) {
            REQUIRE(missiles.bursts().size() == 1);
            REQUIRE(missiles.bursts()[0].creatures.size() == 1);
            CHECK(missiles.bursts()[0].creatures[0].id == great.id);
        }
    }
    CHECK(greatHits == 1);
    // The swarm's wait is its own to keep: offered free, it is reached on every update the ring
    // harms, each hit carrying what is left of the blast and a fifteenth, a second at least.
    REQUIRE(holds.size() > 1);
    CHECK(holds.front() == Approx(1.0f + EnemyMissiles::kBlastSlack));
    for (const f32 hold : holds) {
        CHECK(hold >= effect_fade::kSpreadLeast);
    }
}

TEST_CASE("a missile sent back strikes one of the swarm through its world wait and holds it a "
          "quarter second",
          "[game][enemies][enemy-reflect][hit-wait]") {
    // StartMissile ORs 0x01000000 into every missile (0x80030988) and turning it back keeps it
    // (0x800957C8-0x800957D4), so its enemy test ignores fxhittime (0x80095D94-0x80095DCC);
    // its fade is a quarter second, three more through what it pierces (0x80095160-0x800951B0).
    const bool pierces = GENERATE(false, true);
    const bool swarmBody = GENERATE(true, false);
    CAPTURE(pierces, swarmBody);
    EnemyMissiles missiles;
    auto shielded = playerAt({0, 0, 10});
    shielded.reflects = true;
    const std::array party{shielded};
    MissileTarget thrower{4, {0, 0, -5}, 1.0f, 6.0f};
    thrower.sharesWorldWait = swarmBody;
    thrower.worldHeld = swarmBody;
    const std::array swarm{thrower};
    const EnemyMissileKind kind = pierces ? *enemyMissileOf(kGarmBroodKind, EnemyMissileKind::kBolt)
                                          : EnemyMissileKind::bolt(20, 25, 0.3f);
    REQUIRE(kind.pierces() == pierces);
    missiles.launch(kind, {0, 3, 0}, {0, 3, 20}, 1, nullptr, 2);
    std::vector<EnemyMissileHit> struck;
    for (s32 frame = 0; frame < 120 && missiles.count() > 0; ++frame) {
        missiles.update(kStep, nullptr, party, swarm);
        for (const EnemyMissileHit& hit : missiles.takeHits()) {
            if (hit.target >= 0) {
                struck.push_back(hit);
            }
        }
    }
    REQUIRE(struck.size() == 1);
    CHECK(struck[0].target == thrower.id);
    CHECK_FALSE(struck[0].fromBurst);
    const f32 fade = pierces ? effect_fade::kPierce + effect_fade::kShot : effect_fade::kShot;
    CHECK(struck[0].hold == (swarmBody ? fade : 0.0f));
}

TEST_CASE("the garm's bolt pierces the players it hurts and the items in its way, growing as it "
          "leaves",
          "[game][enemies][enemy-pierce]") {
    const EnemyMissileKind garm = *enemyMissileOf(27, EnemyMissileKind::kBolt);
    REQUIRE(garm.pierces());
    CHECK((garm.hitFlags() & EnemyMissileKind::kPierces) != 0);
    Obstacle chest;
    chest.centre = Vec3{0, 0, 10};
    chest.halfAcross = 1.0f;
    chest.halfAlong = 1.0f;
    chest.height = 6.0f;
    const std::array party{playerAt({0, 0, 20}, 0), playerAt({0, 0, 40}, 1)};
    EnemyMissiles missiles;
    missiles.launch(garm, {0, 3, 0}, {0, 3, 60}, 1, nullptr, 5);
    std::vector<EnemyMissileHit> hits;
    for (s32 frame = 0; frame < 30 && missiles.count() > 0; ++frame) {
        missiles.update(kStep, nullptr, party, {}, std::array{MissileStop::of(chest)});
        const auto taken = missiles.takeHits();
        hits.insert(hits.end(), taken.begin(), taken.end());
    }
    REQUIRE(hits.size() >= 2);
    CHECK(hits[0].player == 0);
    CHECK(hits[1].player == 1);
    CHECK(hits[0].damage == 25.0f);
    for (const EnemyMissileHit& hit : hits) {
        CHECK_FALSE(hit.worldContact);
    }
    // A player the bolt stays in is hurt again only after a quarter of a second.
    EnemyMissiles slow;
    EnemyMissileKind crawl = garm;
    crawl.speed = 1.0f;
    slow.launch(crawl, {0, 3, 0}, {0, 3, 60}, 1, nullptr, 5);
    const std::array inside{playerAt({0, 0, 0.5f}, 0)};
    s32 times = 0;
    for (s32 frame = 0; frame < 30; ++frame) { // a second
        slow.update(kStep, nullptr, inside);
        times += static_cast<s32>(slow.takeHits().size());
    }
    CHECK(times == 4);
    CHECK(slow.missile(0).lived == Approx(1.0f).margin(0.01f));
}

TEST_CASE("the brood's death shot is held where it starts for its burst, then flies at twenty a "
          "second through players, walls and items for three seconds",
          "[game][enemies][death-shot]") {
    // StartEnemyDeathFX: velocity 20 (0x803480F0), collision radius and morph time 3
    // (0x803480F8), power 50 (0x803480FC), damage type 0x100020, effect flags 0x8C01 (no
    // world or item collision); the morph flag holds it still until DEATHFX2 takes over.
    EnemyMissileKind kind = EnemyMissileKind::deathShot();
    CHECK(kind.slot == EnemyMissileKind::kDeathShot);
    CHECK(kind.damage == 50.0f);
    CHECK(kind.speed == 20.0f);
    CHECK(kind.radius == 3.0f);
    CHECK(kind.weight == 0.0f);
    CHECK(kind.throughWorld);
    CHECK(kind.pierces());
    CHECK(kind.hitFlags() == 0x100020u);
    kind.held = 0.5f;
    // A floor with a wall across it at z 10, a chest at z 15, players on the corpse, at 20
    // and at 40.
    std::vector<CollisionTriangle> level = floor();
    level.push_back(triangle({-12, 0, 10}, {12, 8, 10}, {12, 0, 10}, {0, 0, -1}));
    level.push_back(triangle({-12, 0, 10}, {-12, 8, 10}, {12, 8, 10}, {0, 0, -1}));
    WorldCollision collision;
    collision.build(level);
    Obstacle chest;
    chest.centre = Vec3{0, 0, 15};
    chest.halfAcross = 2.0f;
    chest.halfAlong = 1.0f;
    chest.height = 6.0f;
    const std::array party{playerAt({0, 0, 2}, 0), playerAt({0, 0, 20}, 1),
                           playerAt({0, 0, 40}, 2)};
    EnemyMissiles missiles;
    missiles.launch(kind, {0, 0, 0}, {0, 0, 1}, 1, nullptr, -1);
    REQUIRE(missiles.count() == 1);
    CHECK(missiles.missile(0).heldLeft == 0.5f);
    CHECK(missiles.missile(0).secondsLeft == 3.5f);
    std::vector<EnemyMissileHit> hits;
    const auto run = [&](s32 frames) {
        for (s32 frame = 0; frame < frames; ++frame) {
            missiles.update(kStep, &collision, party, {}, std::array{MissileStop::of(chest)});
            const auto taken = missiles.takeHits();
            hits.insert(hits.end(), taken.begin(), taken.end());
        }
    };
    run(15); // half a second: held, striking the one standing in it every quarter second
    REQUIRE(missiles.count() == 1);
    CHECK(missiles.missile(0).position == Vec3{0, 0, 0});
    CHECK(hits.size() == 2);
    for (const EnemyMissileHit& hit : hits) {
        CHECK(hit.player == 0);
        CHECK(hit.damage == 50.0f);
        CHECK(hit.flags == 0x100020u);
        CHECK_FALSE(hit.worldContact);
    }
    run(15); // through the wall
    REQUIRE(missiles.count() == 1);
    CHECK(missiles.missile(0).position.z == Approx(10.0f).margin(0.05f));
    run(60); // past the chest and both players
    REQUIRE(missiles.count() == 1);
    CHECK(missiles.missile(0).position.z == Approx(50.0f).margin(0.05f));
    // Each is hurt as it is reached and again a quarter of a second on, still within it:
    // three units of shot and one of player make eight of overlap, two fifths of a second.
    const auto struck = [&](s32 player) {
        return std::ranges::count_if(
            hits, [&](const EnemyMissileHit& hit) { return hit.player == player; });
    };
    CHECK(struck(1) == 2);
    CHECK(struck(2) == 2);
    CHECK(std::ranges::none_of(hits, [](const EnemyMissileHit& hit) { return hit.worldContact; }));
    run(16); // its three seconds of flight are up
    CHECK(missiles.count() == 0);
}

TEST_CASE("a standing safe rock takes a missile's blow, and stops even the garm's bolt while it "
          "stands",
          "[game][enemies][enemy-missile-items]") {
    Obstacle cover;
    cover.centre = Vec3{0, 0, 10};
    cover.cylinderRadius = 2.0f;
    cover.halfAcross = 2.0f;
    cover.halfAlong = 2.0f;
    cover.height = 6.0f;
    const std::array party{playerAt({0, 0, 20})};
    const auto shoot = [&](const EnemyMissileKind& kind, const MissileStop& rock) {
        EnemyMissiles missiles;
        missiles.launch(kind, {0, 3, 0}, {0, 3, 20}, 1, nullptr, 0);
        std::vector<EnemyMissileHit> hits;
        std::vector<RockHit> blows;
        for (s32 frame = 0; frame < 60 && missiles.count() > 0; ++frame) {
            missiles.update(kStep, nullptr, party, {}, std::array{rock});
            const auto taken = missiles.takeHits();
            hits.insert(hits.end(), taken.begin(), taken.end());
            const auto dealt = missiles.takeRockHits();
            blows.insert(blows.end(), dealt.begin(), dealt.end());
        }
        return std::pair{hits, blows};
    };
    const MissileStop rock{.box = cover, .rock = 3, .rockHealth = 30, .rockArmor = 0};
    const auto [hits, blows] = shoot(EnemyMissileKind::bolt(10, 25, 0.3f), rock);
    REQUIRE(blows.size() == 1);
    CHECK(blows[0].rock == 3);
    CHECK(blows[0].damage == 10.0f);
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].worldContact); // it stops there, the player behind untouched

    const EnemyMissileKind garm = *enemyMissileOf(27, EnemyMissileKind::kBolt);
    const auto [held, struck] = shoot(garm, rock);
    CHECK(struck.size() == 1);
    REQUIRE(held.size() == 1);
    CHECK(held[0].player == -1); // a rock left standing stops it
    // One its blow brings down lets it through to the player.
    MissileStop brittle = rock;
    brittle.rockHealth = 5;
    const auto [through, felled] = shoot(garm, brittle);
    // (The level deals each blow before the next frame; left standing here, it is struck again.)
    CHECK_FALSE(felled.empty());
    REQUIRE_FALSE(through.empty());
    CHECK(through[0].player == 0);
}
TEST_CASE("blast rings forward their reach and damage type for the level's pickups",
          "[game][enemies][enemy-gas]") {
    EnemyMissiles missiles;
    EnemyBlast gas;
    gas.position = Vec3{0, 0, 0};
    gas.radius = 7.5f;
    gas.damage = 10.0f;
    gas.flags = EnemyBlast::kGas;
    gas.stages = {1.0f};
    missiles.blast(gas);
    EnemyBlast fire = gas;
    fire.flags = 0x421;
    missiles.blast(fire);
    std::vector<PickupBlastReach> reaches;
    for (s32 frame = 0; frame < 30; ++frame) {
        missiles.update(kStep, nullptr, {});
        const auto taken = missiles.takePickupBlasts();
        CHECK(taken.size() % 2 == 0);
        for (usize i = 0; i < taken.size(); i += 2) {
            CHECK(taken[i].flags == EnemyBlast::kGas);
            CHECK(taken[i + 1].flags == 0x421);
            CHECK(taken[i].radius == taken[i + 1].radius);
            CHECK(taken[i].damage == taken[i + 1].damage);
        }
        reaches.insert(reaches.end(), taken.begin(), taken.end());
    }
    REQUIRE(reaches.size() > 2);
    CHECK(reaches.front().damage == Approx(15.0f * (1.0f - 0.33f)).margin(0.5f));
    CHECK(reaches.back().radius > reaches.front().radius);
    CHECK(reaches.back().radius <= 7.5f);
    CHECK(reaches.size() > 30); // both blasts, each stopping two thirds through
    CHECK(reaches.size() < 60);
    missiles.clear();
    CHECK(missiles.takePickupBlasts().empty());
}

TEST_CASE("while the swarm is shrunk what it throws is that size and does half, and what was "
          "thrown before keeps its harm",
          "[game][enemies][shrink]") {
    EnemyMissiles missiles;
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 20.0f})};
    const EnemyMissileKind arrow = EnemyMissileKind::arrow();
    missiles.launch(arrow, Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 3.0f, 20.0f}, 1.0f, nullptr, 2);
    missiles.setShrink(0.667f);
    CHECK(missiles.shrink() == Approx(0.667f));
    missiles.launch(arrow, Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 3.0f, 20.0f}, 1.0f, nullptr, 3);
    REQUIRE(missiles.count() == 2);
    CHECK(missiles.missile(0).kind.damage == Approx(arrow.damage));
    CHECK(missiles.missile(0).scale == 1.0f);
    CHECK(missiles.missile(1).kind.damage == Approx(0.5f * arrow.damage));
    CHECK(missiles.missile(1).scale == Approx(0.667f));
    std::vector<EnemyMissileHit> hits;
    for (s32 i = 0; i < 90 && hits.size() < 2; ++i) {
        missiles.update(kStep, nullptr, party);
        for (const EnemyMissileHit& hit : missiles.takeHits()) {
            hits.push_back(hit);
        }
    }
    REQUIRE(hits.size() == 2);
    for (const EnemyMissileHit& hit : hits) {
        CHECK(hit.player == 0);
        CHECK(hit.damage == Approx(hit.shooter == 2 ? arrow.damage : 0.5f * arrow.damage));
    }
    // Whole again, the next throw is whole.
    missiles.setShrink(1.0f);
    missiles.launch(arrow, Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 3.0f, 20.0f}, 1.0f, nullptr, 4);
    REQUIRE(missiles.count() == 1);
    CHECK(missiles.missile(0).kind.damage == Approx(arrow.damage));
    CHECK(missiles.missile(0).scale == 1.0f);
}
TEST_CASE("only the original's missile rows give a kind something to throw",
          "[game][enemies][enemy-traits]") {
    // Ten kinds share the shot and the lob; a bolt of one's own is the demon's,
    // sorcerer's, plague's, ghost's, warlock's and garm's; the worm has three of its own.
    constexpr std::array<s32, 10> kShared{1, 4, 7, 10, 13, 14, 16, 19, 23, 24};
    constexpr std::array<s32, 6> kOwnBolt{2, 7, 14, 20, 24, 27};
    for (s32 kind = -1; kind <= 45; ++kind) {
        CAPTURE(kind);
        if (kind == 17) {
            for (const s32 slot : {0, 1, 2}) {
                const auto bolt = enemyMissileOf(kind, slot);
                REQUIRE(bolt.has_value());
                CHECK(bolt->slot == slot);
                CHECK(bolt->damage == 5.0f * static_cast<f32>(slot + 1));
            }
            CHECK_FALSE(enemyMissileOf(kind, 3).has_value());
            continue;
        }
        const bool shared = std::ranges::contains(kShared, kind);
        const auto arrow = enemyMissileOf(kind, EnemyMissileKind::kArrow);
        const auto bomb = enemyMissileOf(kind, EnemyMissileKind::kBomb);
        CHECK(arrow.has_value() == shared);
        CHECK(bomb.has_value() == shared);
        if (shared) {
            CHECK(*arrow == EnemyMissileKind::arrow());
            CHECK(*bomb == EnemyMissileKind::bomb());
        }
        CHECK(enemyMissileOf(kind, EnemyMissileKind::kBolt).has_value() ==
              std::ranges::contains(kOwnBolt, kind));
        CHECK_FALSE(enemyMissileOf(kind, EnemyMissileKind::kDeathShot).has_value());
    }
}

TEST_CASE("every kind and slot keeps its missile and launch point from the original's table",
          "[game][enemies][enemy-traits]") {
    // Each kind and slot that throws something; every other throws nothing.
    struct Thrown {
        s32 kind;
        s32 slot;
        s32 missileSlot;
        u32 flags;
        f32 damage;
        f32 speed;
        f32 radius;
        f32 burstRadius;
        Vec3 spin;
        f32 weight;
        f32 held;
        bool throughWorld;
    };
    constexpr std::array<Thrown, 29> kThrown{{
        {1, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {1, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {2, 2, 2, 0x1U, 15.0f, 25.0f, 0.3f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {4, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {4, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {7, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {7, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {7, 2, 2, 0x3U, 20.0f, 20.0f, 0.2f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {10, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {10, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {13, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {13, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {14, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {14, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {14, 2, 2, 0x0U, 15.0f, 25.0f, 0.3f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {16, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {16, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {17, 0, 0, 0x0U, 5.0f, 15.0f, 0.3f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {17, 1, 1, 0x0U, 10.0f, 20.0f, 0.3f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {17, 2, 2, 0x0U, 15.0f, 25.0f, 0.3f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {19, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {19, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {20, 2, 2, 0x1U, 15.0f, 25.0f, 0.3f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {23, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {23, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {24, 0, 0, 0x0U, 10.0f, 25.0f, 0.5f, 0.0f, {0.0f, 0.0f, 0.0f}, 30.0f, 0.0f, false},
        {24, 1, 1, 0x10U, 10.0f, 20.0f, 0.2f, 3.0f, {0.0f, 1.0f, 0.0f}, 35.0f, 0.0f, false},
        {24, 2, 2, 0x3U, 20.0f, 20.0f, 0.2f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, false},
        {27, 2, 2, 0x100002U, 25.0f, 80.0f, 2.0f, 0.0f, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, false},
    }};
    // Where a kind with no launch point of its own throws from, by slot, then the kinds and
    // slots with their own.
    struct SlotLaunch {
        s32 slot;
        f32 height;
        f32 shift;
    };
    constexpr std::array<SlotLaunch, 5> kSlotLaunches{
        {{-1, 2.5f, 0.0f}, {0, 2.5f, 0.0f}, {1, 2.5f, 0.0f}, {2, 0.0f, 0.0f}, {3, 2.5f, 0.0f}}};
    struct Launch {
        s32 kind;
        s32 slot;
        f32 height;
        f32 shift;
    };
    constexpr std::array<Launch, 17> kLaunches{{
        {4, 0, 1.5f, 0.0f},
        {7, 2, 1.5f, 0.0f},
        {13, 0, 1.0f, 0.0f},
        {14, 0, 1.5f, 0.0f},
        {14, 2, 1.0f, 0.0f},
        {17, -1, 2.0f, 2.0f},
        {17, 0, 2.0f, 2.0f},
        {17, 1, 2.0f, 2.0f},
        {17, 2, 2.0f, 2.0f},
        {17, 3, 2.0f, 2.0f},
        {23, 0, 0.0f, 0.0f},
        {23, 1, 0.0f, -2.5f},
        {24, 2, 1.5f, 0.0f},
        {27, -1, 0.0f, 0.0f},
        {27, 0, 0.0f, 0.0f},
        {27, 1, 0.0f, 0.0f},
        {27, 3, 0.0f, 0.0f},
    }};
    std::vector<s32> kinds{std::numeric_limits<s32>::min(), std::numeric_limits<s32>::max()};
    for (s32 kind = -1; kind <= 45; ++kind) {
        kinds.push_back(kind);
    }
    for (const s32 kind : kinds) {
        for (s32 slot = -1; slot <= 3; ++slot) {
            CAPTURE(kind, slot);
            const auto missile = enemyMissileOf(kind, slot);
            // MSVC's checked array iterator is not a pointer; keep the portable iterator type.
            // NOLINTNEXTLINE(readability-qualified-auto)
            const auto thrown = std::ranges::find_if(
                kThrown, [&](const Thrown& row) { return row.kind == kind && row.slot == slot; });
            REQUIRE(missile.has_value() == (thrown != kThrown.end()));
            if (missile.has_value()) {
                CHECK(missile->slot == thrown->missileSlot);
                CHECK(missile->flags == thrown->flags);
                CHECK(missile->damage == thrown->damage);
                CHECK(missile->speed == thrown->speed);
                CHECK(missile->radius == thrown->radius);
                CHECK(missile->burstRadius == thrown->burstRadius);
                CHECK(missile->spin == thrown->spin);
                CHECK(missile->weight == thrown->weight);
                CHECK(missile->held == thrown->held);
                CHECK(missile->throughWorld == thrown->throughWorld);
            }
            // MSVC's checked array iterator is not a pointer; keep the portable iterator type.
            // NOLINTNEXTLINE(readability-qualified-auto)
            const auto own = std::ranges::find_if(
                kLaunches, [&](const Launch& row) { return row.kind == kind && row.slot == slot; });
            // MSVC's checked array iterator is not a pointer; keep the portable iterator type.
            // NOLINTNEXTLINE(readability-qualified-auto)
            const auto plain = std::ranges::find(kSlotLaunches, slot, &SlotLaunch::slot);
            REQUIRE(plain != kSlotLaunches.end());
            const EnemyLaunchPoint point = enemyLaunchPointOf(kind, slot);
            CHECK(point.height == (own != kLaunches.end() ? own->height : plain->height));
            CHECK(point.shift == (own != kLaunches.end() ? own->shift : plain->shift));
        }
    }
}

/** Maze of Illusion's world, with the one-player archer on the south walk of its ring of low walls
 * (item 34, 3.5 units inside the invisible fence J4#19 that stands on them) and a character on the
 * floor across the gap south of the ring. */
struct MazeRing {
    WorldLayout layout;
    WorldCollision collision;
    Vec3 archer{0.0f}; ///< its middle
    EnemyView player;
};

MazeRing mazeRing(const std::filesystem::path& dir) {
    MazeRing maze;
    REQUIRE(maze.layout.load(dir));
    REQUIRE(maze.collision.load(dir, maze.layout));
    REQUIRE(maze.layout.objects().at(693).name == "J4#19");
    REQUIRE(maze.layout.objects().at(114).name == "J4#09");
    const ItemInstance& archer = maze.layout.itemInstances().at(34);
    REQUIRE(maze.layout.itemInfos().at(static_cast<usize>(archer.info)).name == "GRU");
    const auto stand = maze.collision.floorAt(archer.position, 2.0f, 6.0f);
    REQUIRE(stand);
    maze.archer = Vec3{archer.position.x, stand->y + 3.0f, archer.position.z};
    const Vec3 across{archer.position.x, archer.position.y, -52.0f};
    const auto floor = maze.collision.floorAt(across, 2.0f, 6.0f);
    REQUIRE(floor);
    maze.player = characterAt(Vec3{across.x, floor->y, across.z});
    return maze;
}

TEST_CASE("Maze of Illusion's archer shoots through the invisible fence on the ring of low walls",
          "[game][enemies][assets][body-fence]") {
    const auto dir = test::assetOrSkip("LEVELS/LEVELJ4/WORLDS.PS2").parent_path();
    const MazeRing maze = mazeRing(dir);
    const auto arrow = enemyMissileOf(enemy_type::kImp, EnemyMissileKind::kArrow);
    REQUIRE(arrow);
    const std::array party{maze.player};
    // Thrown as the archer throws it: from its middle at the character's, facing south.
    EnemyMissileLaunch launch;
    launch.body = maze.archer;
    launch.target = party[0].position + Vec3{0.0f, 0.5f * party[0].height, 0.0f};
    launch.facing = std::numbers::pi_v<f32>;
    launch.point = enemyLaunchPointOf(enemy_type::kImp, EnemyMissileKind::kArrow);
    launch.shooter = 6;
    EnemyMissiles missiles;
    REQUIRE(missiles.launch(*arrow, launch, &maze.collision));
    std::vector<EnemyMissileHit> hits;
    for (s32 frame = 0; frame < 120 && hits.empty(); ++frame) {
        missiles.update(kStep, &maze.collision, party);
        hits = missiles.takeHits();
    }
    REQUIRE(hits.size() == 1);
    CHECK_FALSE(hits[0].worldContact);
    CHECK(hits[0].player == 0);
}

TEST_CASE("the Fields zombie's lob skims a lofted post by its half-size sweep onto the player on "
          "the spikes, where a lob twice its size bursts on the post",
          "[game][enemies][assets][missile-sweep]") {
    const auto dir = test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path();
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    WorldCollision collision;
    REQUIRE(collision.load(dir, layout));
    const auto& objects = layout.objects();
    const auto named = std::ranges::find_if(
        objects, [](const WorldObject& object) { return object.name == "G1LOFTEDSU#151"; });
    REQUIRE(named != objects.end());
    const auto post = static_cast<s32>(named - objects.begin());
    const Vec3 thrownFrom{-26.184f, 33.605f, -139.026f};
    const Vec3 spikeBedMiddle{-36.2f, 29.95f, -125.3f};
    const std::array party{characterAt(Vec3{-36.2f, 26.117f, -125.3f})};
    constexpr f32 kSceneTick = 1.0f / 60.0f;
    constexpr s32 kMostTicks = 120;
    const auto firstHits = [&](f32 radius) {
        EnemyMissileKind bomb = EnemyMissileKind::bomb();
        bomb.radius = radius;
        EnemyMissiles missiles;
        missiles.launch(bomb, thrownFrom, spikeBedMiddle, 1.0f, nullptr, 0);
        std::vector<EnemyMissileHit> hits;
        for (s32 tick = 0; tick < kMostTicks && hits.empty(); ++tick) {
            missiles.update(kSceneTick, &collision, party);
            hits = missiles.takeHits();
        }
        return hits;
    };
    const f32 bombRadius = EnemyMissileKind::bomb().radius;
    const auto skimmed = firstHits(bombRadius);
    REQUIRE_FALSE(skimmed.empty());
    CHECK_FALSE(skimmed[0].worldContact);
    CHECK(skimmed[0].player == 0);
    const auto stopped = firstHits(2.0f * bombRadius);
    REQUIRE_FALSE(stopped.empty());
    CHECK(stopped[0].worldContact);
    CHECK(stopped[0].worldObject == post);
}

} // namespace
