#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include "engine/assets/ItemArchive.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/GruntArchive.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/Generators.h"
#include "game/enemies/MixedBroodFlyweight.h"
#include "game/level/TowerAccess.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct Birth {
    s32 kind = -1;
    s32 tier = 0;
    s32 algorithm = -1;
    bool operator==(const Birth&) const = default;
};

struct Brood {
    s32 realm = -1;
    s32 generatorKind = 0;
    std::array<Birth, 4> births;
};

constexpr std::array<Brood, 2> kBroods{{{.realm = TowerAccess::kTempleWorld,
                                         .generatorKind = Generators::kTempleBrood,
                                         .births = {{{enemy_type::kIce, 2, 7},
                                                     {enemy_type::kImp, 2, 7},
                                                     {enemy_type::kPlague, 2, 7},
                                                     {enemy_type::kZombie, 2, 7}}}},
                                        {.realm = TowerAccess::kUnderworldWorld,
                                         .generatorKind = Generators::kHellBrood,
                                         .births = {{{enemy_type::kDemon, 3, 30},
                                                     {enemy_type::kWarlock, 3, 30},
                                                     {enemy_type::kGhost, 3, 7},
                                                     {enemy_type::kSky, 3, 7}}}}}};

void writeSwarmArchive(const std::filesystem::path& root, s32 kind) {
    constexpr std::string_view kGruntTree = "GRU1";
    const auto grunt = root / "MONSTERS/GRU";
    const EnemyKind& species = enemyKind(kind);
    const auto archive = root / "MONSTERS" / species.name;
    std::filesystem::copy(grunt, archive);
    std::string trees = readTextFile(grunt / "animations.json");
    trees.replace(trees.find(kGruntTree), kGruntTree.size(), std::format("{}1", species.prefix));
    writeTextFile(archive / "animations.json", trees);
}

class BroodStage {
public:
    explicit BroodStage(const Brood& brood, std::optional<s32> missing = {})
        : m_brood(brood), m_root(test::scratchDirectory("mixed-brood")) {
        test::writeGruntArchive(m_root);
        for (const Birth& birth : brood.births) {
            if (birth.kind != missing) {
                writeSwarmArchive(m_root, birth.kind);
            }
        }
        REQUIRE(m_items.load(m_root / "MONSTERS/GRU"));
        enemies.open(m_device, m_root, nullptr, Enemies::kMost, {}, 1);
    }

    bool bind(std::string_view instances) {
        writeTextFile(m_root / "world.json", std::format(R"({{
          "objects":[{{"name":"GROUND","position":[0,0,0]}}],
          "itemInfos":[{{"type":3,"name":"SPECIAL","radius":2,"height":5,"hitPoints":10}}],
          "itemInstances":[{}]}})",
                                                         instances));
        WorldLayout layout;
        REQUIRE(layout.load(m_root));
        return generators.bind(m_device, layout, enemies, nullptr, {}, 1, {}, m_brood.realm,
                               &m_items);
    }

    std::optional<s32> stand(s32 tier) {
        return generators.spawn(m_device, enemies, m_brood.generatorKind, tier, {}, 0);
    }

    std::vector<Birth> breed(usize count) {
        const std::array party{EnemyView{.position = {0, 0, -30}}};
        std::vector<Birth> births;
        for (usize birth = 0; birth < count; ++birth) {
            generators.update(std::max(generators.countdownOf(0), 1), enemies, party);
            generators.update(1, enemies, party);
            REQUIRE(static_cast<usize>(generators.bredOf(0)) == birth + 1);
            REQUIRE(enemies.alive(0));
            births.push_back({enemies.kindOf(0), enemies.tierOf(0), enemies.algorithmOf(0)});
            clearTheWay();
        }
        return births;
    }

    Enemies enemies;
    Generators generators;

private:
    void clearTheWay() {
        EnemyHit blow;
        blow.damage = 100000;
        enemies.hurt(0, blow);
        for (s32 frame = 0; frame < 600 && enemies.count() > 0; ++frame) {
            enemies.update(2, 1.0f / 30.0f, {});
        }
        REQUIRE(enemies.count() == 0);
    }

    const Brood& m_brood;
    std::filesystem::path m_root;
    test::FakeRenderDevice m_device;
    ItemArchive m_items;
};

std::vector<Birth> twoRoundsOf(const Brood& brood) {
    std::vector<Birth> rounds{brood.births.begin(), brood.births.end()};
    rounds.insert(rounds.end(), brood.births.begin(), brood.births.end());
    return rounds;
}

TEST_CASE("the temple and the underworld name their brood's four kinds, and no other realm has one",
          "[enemies][generators][mixed-brood]") {
    for (const Brood& brood : kBroods) {
        CAPTURE(brood.realm);
        CHECK(std::ranges::equal(MixedBroodFlyweight::broodKinds(brood.realm), brood.births, {}, {},
                                 &Birth::kind));
    }
    for (s32 realm = -1; realm <= TowerAccess::kWorldCount; ++realm) {
        CAPTURE(realm);
        CHECK(MixedBroodFlyweight::broodKinds(realm).empty() ==
              (std::ranges::find(kBroods, realm, &Brood::realm) == kBroods.end()));
    }
    CHECK(MixedBroodFlyweight::broodKinds(std::numeric_limits<s32>::min()).empty());
    CHECK(MixedBroodFlyweight::broodKinds(std::numeric_limits<s32>::max()).empty());
}

TEST_CASE("a level's mixed brood breeds the named kinds in turn at its realm's strength",
          "[enemies][generators][mixed-brood]") {
    const Brood brood = GENERATE(from_range(kBroods));
    CAPTURE(brood.realm);
    BroodStage stage(brood);
    REQUIRE(stage.bind(R"({"info":0,"position":[0,0,0],"params":[1,0,7,0,16,0,1,0,0,0,0,0]})"));
    REQUIRE(stage.generators.count() == 1);
    CHECK(stage.generators.kindOf(0) == brood.generatorKind);
    CHECK(stage.generators.tierOf(0) == brood.births[0].tier);
    for (const s32 kind : MixedBroodFlyweight::broodKinds(brood.realm)) {
        CHECK(stage.enemies.kindLoaded(kind));
    }
    const std::vector<Birth> expected = twoRoundsOf(brood);
    CHECK(stage.breed(expected.size()) == expected);
}

TEST_CASE("a mixed brood that the console stands breeds as a level's does, whatever tier is asked",
          "[enemies][generators][mixed-brood]") {
    const Brood brood = GENERATE(from_range(kBroods));
    const s32 tier = GENERATE(1, 2, 3);
    CAPTURE(brood.realm, tier);
    BroodStage stage(brood);
    REQUIRE(stage.bind(""));
    REQUIRE(stage.stand(tier) == 0);
    CHECK(stage.generators.tierOf(0) == brood.births[0].tier);
    const std::vector<Birth> expected{brood.births.begin(), brood.births.end()};
    CHECK(stage.breed(expected.size()) == expected);
}

TEST_CASE("the console stands no mixed brood while one of its kinds has no archive",
          "[enemies][generators][mixed-brood]") {
    const Brood brood = GENERATE(from_range(kBroods));
    const usize missing = GENERATE(0U, 1U, 2U, 3U);
    CAPTURE(brood.realm, missing);
    BroodStage stage(brood, brood.births.at(missing).kind);
    REQUIRE(stage.bind(""));
    CHECK_FALSE(stage.stand(1));
    CHECK(stage.generators.count() == 0);
}

} // namespace
