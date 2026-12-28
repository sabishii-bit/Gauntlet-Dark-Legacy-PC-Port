#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/ItemArchive.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/world/TreeModel.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/GruntArchive.h"
#include "fixtures/NativeModelFixture.h"
#include "game/enemies/DeathTestSupport.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/level/NativeStateResources.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct NamedTree {
    std::string_view name;
    usize parts = 1;
};

std::string treeText(const NamedTree& tree) {
    std::string nodes;
    for (usize part = 0; part < tree.parts; ++part) {
        nodes +=
            std::format(R"({}{{"name":"BODY{}","object":"BODY","parent":-1,"position":[0,0,0]}})",
                        part == 0 ? "" : ",", part);
    }
    return std::format(
        R"({{"name":"{}","nodes":[{}],"sequences":[{{"name":"READY","frames":10,"rate":30}}]}})",
        tree.name, nodes);
}

std::filesystem::path gruntArchive(const std::vector<NamedTree>& trees) {
    const auto root = test::scratchDirectory("enemy-kind-loading");
    const auto archive = root / "MONSTERS/GRU";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    std::string text;
    for (const NamedTree& tree : trees) {
        text += (text.empty() ? "" : ",") + treeText(tree);
    }
    writeTextFile(archive / "animations.json", std::format(R"({{"trees":[{}],
        "textureAnimations":[{{"name":"SKIN","texture":0,"source":-3,
                               "frames":60,"rate":2,"flag":-1}}]}})",
                                                           text));
    return root;
}

struct WarmingSwarm {
    test::FakeRenderDevice device;
    Enemies enemies;
    NativeStateResources resources;

    explicit WarmingSwarm(const std::filesystem::path& root) {
        enemies.open(device, root, nullptr, 4, {}, 752);
    }

    NativeStateDigest::Digest digest() {
        REQUIRE(enemies.registerNativeResources(resources, "stage/warming/swarm"));
        NativeStateDigest sink(resources.resources());
        REQUIRE(enemies.appendNativeDigest(sink));
        const auto value = sink.checkedFinish();
        REQUIRE(value);
        return *value;
    }

    void spawn(s32 kind) {
        EnemySpawn spawn;
        spawn.kind = kind;
        spawn.placed = true;
        spawn.algorithm = kChaseWay;
        REQUIRE(enemies.spawn(spawn, {}) == 0);
    }

    void step() {
        EnemyView player;
        player.player = 0;
        player.position = {5, 0, 18};
        enemies.update(1, 1.0f / 60, std::array{player});
    }
};

std::filesystem::path warmingRoot() {
    const auto root = test::scratchDirectory("enemy-kind-warming");
    test::writeGruntArchive(root);
    return root;
}

TEST_CASE("a kind asked for before the enemies are opened is refused",
          "[game][enemies][kind-loading]") {
    Enemies enemies;
    CHECK_FALSE(enemies.loadKind(kItKind));
    CHECK_FALSE(enemies.kindLoaded(kItKind));
}

TEST_CASE("a kind out of range is refused before any archive is asked for",
          "[game][enemies][kind-loading]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, {}, nullptr, 1, {}, 1);
    std::vector<s32> asked;
    REQUIRE(enemies.setArchiveLoader([&asked](s32 kind) {
        asked.push_back(kind);
        return std::unique_ptr<ItemArchive>{};
    }));
    CHECK_FALSE(enemies.loadKind(-1));
    CHECK_FALSE(enemies.loadKind(kEnemyKindCount));
    CHECK(asked.empty());
    CHECK_FALSE(enemies.loadKind(kEnemyKindCount - 1));
    CHECK(asked == std::vector<s32>{kEnemyKindCount - 1});
}

TEST_CASE("a second request for a kind finds the stock already there and changes nothing",
          "[game][enemies][kind-loading]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, gruntArchive({{"GRU1"}}), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const ItemArchive* const archive = enemies.archiveOf(kGruntKind);
    const auto textures = device.texturesCreated;
    REQUIRE(archive != nullptr);
    REQUIRE(textures > 0);
    Enemies::LocalSnapshot once;
    REQUIRE(enemies.saveLocal(once));

    CHECK(enemies.loadKind(kGruntKind));

    Enemies::LocalSnapshot twice;
    REQUIRE(enemies.saveLocal(twice));
    CHECK(enemies.archiveOf(kGruntKind) == archive);
    CHECK(device.texturesCreated == textures);
    CHECK(enemies.equalLocal(once, twice));
}

TEST_CASE("a kind taken back by a rewind returns with its own stock and a restarted texture clock",
          "[game][enemies][kind-loading][local-rewind]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, gruntArchive({{"GRU1"}}), nullptr, 1, {}, 1);
    Enemies::LocalSnapshot before;
    REQUIRE(enemies.saveLocal(before));
    REQUIRE(enemies.loadKind(kGruntKind));
    const ItemArchive* const archive = enemies.archiveOf(kGruntKind);
    const auto textures = device.texturesCreated;
    REQUIRE(archive != nullptr);
    REQUIRE(textures > 0);
    Enemies::LocalSnapshot fresh;
    REQUIRE(enemies.saveLocal(fresh));
    enemies.update(2, 1.0f / 30, {});
    REQUIRE(enemies.restoreLocal(before));
    REQUIRE_FALSE(enemies.kindLoaded(kGruntKind));

    CHECK(enemies.loadKind(kGruntKind));

    Enemies::LocalSnapshot returned;
    REQUIRE(enemies.saveLocal(returned));
    CHECK(enemies.archiveOf(kGruntKind) == archive);
    CHECK(device.texturesCreated == textures);
    CHECK(enemies.equalLocal(fresh, returned));
}

TEST_CASE("no other archive loader is accepted once a kind has been loaded",
          "[game][enemies][kind-loading]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, gruntArchive({{"GRU1"}}), nullptr, 1, {}, 1);
    s32 asked = 0;
    const auto nothing = [&asked](s32) {
        ++asked;
        return std::unique_ptr<ItemArchive>{};
    };
    REQUIRE_FALSE(enemies.loadKind(kRatKind));
    REQUIRE(enemies.setArchiveLoader(nothing));
    REQUIRE_FALSE(enemies.loadKind(kGruntKind));
    REQUIRE(asked == 1);
    REQUIRE(enemies.setArchiveLoader({}));
    REQUIRE(enemies.loadKind(kGruntKind));

    CHECK_FALSE(enemies.setArchiveLoader(nothing));
    CHECK_FALSE(enemies.loadKind(kRatKind));
    CHECK(asked == 1);
}

TEST_CASE("an empty archive from the loader is refused even for the kind that needs no body",
          "[game][enemies][kind-loading][it]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, {}, nullptr, 1, {}, 1);
    REQUIRE(enemies.setArchiveLoader([](s32) { return std::make_unique<ItemArchive>(); }));
    CHECK_FALSE(enemies.loadKind(kItKind));
    CHECK_FALSE(enemies.kindLoaded(kItKind));
}

TEST_CASE("each tier variant and shot of a kind wears the tree named for it",
          "[game][enemies][kind-loading]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device,
                 gruntArchive({{"GRU_FBALL", 3},
                               {"GRU_BOMB", 2},
                               {"GRU_ARROW", 1},
                               {"GRUS"},
                               {"GRUB"},
                               {"GRUA"},
                               {"GRU3"},
                               {"GRU2"},
                               {"GRU1"}}),
                 nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto worn = [&enemies](s32 tier, s32 variant) {
        const TreeInfo* const tree =
            enemies.appearanceTree({.kind = kGruntKind, .tier = tier, .variant = variant});
        return tree != nullptr ? tree->name : std::string{};
    };
    CHECK(worn(1, 0) == "GRU1");
    CHECK(worn(2, 0) == "GRU2");
    CHECK(worn(3, 0) == "GRU3");
    CHECK(worn(1, kArcherStrength) == "GRUA");
    CHECK(worn(1, kBomberStrength) == "GRUB");
    CHECK(worn(1, kSuicideStrength) == "GRUS");
    for (s32 slot = 0; slot < 3; ++slot) {
        CAPTURE(slot);
        const TreeModel* const shot = enemies.projectileModel(kGruntKind, slot);
        REQUIRE(shot != nullptr);
        CHECK(shot->nodeCount() == static_cast<usize>(slot + 1));
    }
}

TEST_CASE("a sleeping Death wears the statue of its tier", "[game][enemies][kind-loading]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, test::deathArchive(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto worn = [&enemies](s32 tier, bool asleep) {
        const TreeInfo* const tree =
            enemies.appearanceTree({.kind = kDeathKind, .tier = tier, .asleep = asleep});
        return tree != nullptr ? tree->name : std::string{};
    };
    CHECK(worn(1, true) == "DEATHSTATUE1");
    CHECK(worn(2, true) == "DEATHSTATUE2");
    CHECK(worn(1, false) == "DEATH1");
    CHECK(worn(2, false) == "DEATH2");
}

TEST_CASE("IT without a body is registered once and returns after a rewind",
          "[game][enemies][kind-loading][it][local-rewind]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, test::scratchDirectory("it-kind-loading"), nullptr, 1, {}, 1);
    Enemies::LocalSnapshot before;
    REQUIRE(enemies.saveLocal(before));
    REQUIRE(enemies.loadKind(kItKind));
    Enemies::LocalSnapshot once;
    REQUIRE(enemies.saveLocal(once));

    CHECK(enemies.loadKind(kItKind));

    Enemies::LocalSnapshot twice;
    REQUIRE(enemies.saveLocal(twice));
    CHECK(enemies.equalLocal(once, twice));

    REQUIRE(enemies.restoreLocal(before));
    REQUIRE_FALSE(enemies.kindLoaded(kItKind));

    CHECK(enemies.loadKind(kItKind));

    Enemies::LocalSnapshot returned;
    REQUIRE(enemies.saveLocal(returned));
    CHECK(enemies.kindLoaded(kItKind));
    CHECK(enemies.equalLocal(once, returned));
}

TEST_CASE("warming a kind neither admits it nor changes the swarm's digest",
          "[game][enemies][kind-loading][local-rewind]") {
    const s32 kind = GENERATE(kGruntKind, kItKind);
    CAPTURE(kind);
    WarmingSwarm swarm(warmingRoot());
    const auto untouched = swarm.digest();
    Enemies::LocalSnapshot before;
    REQUIRE(swarm.enemies.saveLocal(before));

    CHECK(swarm.enemies.warmKind(kind));
    CHECK(swarm.enemies.warmKind(kind));

    CHECK_FALSE(swarm.enemies.kindLoaded(kind));
    CHECK(swarm.enemies.archiveOf(kind) == nullptr);
    CHECK(swarm.digest() == untouched);
    Enemies::LocalSnapshot after;
    REQUIRE(swarm.enemies.saveLocal(after));
    CHECK(swarm.enemies.equalLocal(before, after));
    REQUIRE(swarm.enemies.loadKind(kind));
    CHECK(swarm.digest() != untouched);
    CHECK(swarm.enemies.restoreLocal(before));
    CHECK_FALSE(swarm.enemies.kindLoaded(kind));
    CHECK(swarm.digest() == untouched);
}

TEST_CASE("a warmed kind joins the swarm exactly as one loaded cold",
          "[game][enemies][kind-loading]") {
    const s32 kind = GENERATE(kGruntKind, kItKind);
    CAPTURE(kind);
    const auto root = warmingRoot();
    WarmingSwarm warmed(root);
    WarmingSwarm cold(root);
    REQUIRE(warmed.enemies.warmKind(kind));
    const auto textures = warmed.device.texturesCreated;
    for (s32 tick = 0; tick < 5; ++tick) {
        warmed.step();
        cold.step();
    }

    REQUIRE(warmed.enemies.loadKind(kind));
    REQUIRE(cold.enemies.loadKind(kind));

    CHECK(warmed.digest() == cold.digest());
    warmed.spawn(kind);
    cold.spawn(kind);
    CHECK(warmed.digest() == cold.digest());
    for (s32 tick = 0; tick < 48; ++tick) {
        CAPTURE(tick);
        warmed.step();
        cold.step();
        REQUIRE(warmed.digest() == cold.digest());
    }
    CHECK(warmed.device.texturesCreated == textures);
    CHECK(cold.device.texturesCreated == textures);
}

TEST_CASE("warming refuses a kind without an archive and a pool that is not open",
          "[game][enemies][kind-loading]") {
    Enemies closed;
    CHECK_FALSE(closed.warmKind(kItKind));

    WarmingSwarm swarm(warmingRoot());
    CHECK_FALSE(swarm.enemies.warmKind(-1));
    CHECK_FALSE(swarm.enemies.warmKind(kEnemyKindCount));
    CHECK_FALSE(swarm.enemies.warmKind(kRatKind));
    CHECK(swarm.enemies.setArchiveLoader([](s32) { return std::unique_ptr<ItemArchive>{}; }));
    CHECK_FALSE(swarm.enemies.warmKind(kGruntKind));
    CHECK(swarm.enemies.setArchiveLoader({}));
    CHECK(swarm.enemies.warmKind(kGruntKind));
    CHECK_FALSE(swarm.enemies.setArchiveLoader({}));
}

} // namespace
