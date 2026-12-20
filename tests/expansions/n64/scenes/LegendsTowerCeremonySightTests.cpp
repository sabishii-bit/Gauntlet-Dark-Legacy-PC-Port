#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/SpecialMembers.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/world/WorldCamera.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/n64/level/LegendsTowerProgress.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/context/GameServices.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr u64 kEveryObelisk = 0xff;
constexpr std::string_view kCastleWing = "castle1";
constexpr usize kCastleSection = 1;
constexpr f32 kHallRing = 20;
constexpr f32 kHallRingHeight = 7;
constexpr f32 kHallDistance = 55;
constexpr f32 kHallPitch = .05f;
constexpr Vec3 kEntranceCentre{.75f, 0, -11.75f};
constexpr Vec3 kCircleEye{.75f, 12.6785479f, -38.9392319f};
constexpr f32 kEndingOrbitDistance = 20;

struct WallPasses {
    usize blocked = 0;
    usize crowded = 0;
};

constexpr WallPasses kRuneGlideAllowance{.blocked = 14, .crowded = 5};
constexpr std::array<WallPasses, 4> kDoorGlideAllowances{{{.blocked = 12, .crowded = 3},
                                                          {.blocked = 0, .crowded = 0},
                                                          {.blocked = 3, .crowded = 1},
                                                          {.blocked = 16, .crowded = 5}}};
constexpr WallPasses kShardGlideAllowance{.blocked = 0, .crowded = 0};
constexpr WallPasses kWindowGlideAllowance{.blocked = 0, .crowded = 0};
constexpr WallPasses kEndingGlideAllowance{.blocked = 26, .crowded = 23};

Vec3 closestOnTriangle(const Vec3& point, const std::array<Vec3, 3>& triangle) {
    const auto& [a, b, c] = triangle;
    const Vec3 ab = b - a;
    const Vec3 ac = c - a;
    const Vec3 ap = point - a;
    const f32 d1 = glm::dot(ab, ap);
    const f32 d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) {
        return a;
    }
    const Vec3 bp = point - b;
    const f32 d3 = glm::dot(ab, bp);
    const f32 d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) {
        return b;
    }
    const f32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        return a + ab * (d1 / (d1 - d3));
    }
    const Vec3 cp = point - c;
    const f32 d5 = glm::dot(ab, cp);
    const f32 d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) {
        return c;
    }
    const f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        return a + ac * (d2 / (d2 - d6));
    }
    const f32 va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
        return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    }
    const f32 denominator = 1 / (va + vb + vc);
    return a + ab * (vb * denominator) + ac * (vc * denominator);
}

struct CeremonyScene {
    std::filesystem::path root = test::dataDirectory().parent_path() / "assets/n64/extracted";
    std::filesystem::path directory = root / "levels/tower2";
    std::filesystem::path characters;
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    std::shared_ptr<LegendsLevel> level;
    LevelWorld world;
    GameConfig config;
    StringTable strings;
    AssetLocator assets;
    GameServices context;
    PlayScene scene;
    std::optional<formats::LegendsMapStart> arrival;

    CeremonyScene(const LegendsProgress& before, const LegendsProgress& after, bool ending,
                  std::string_view left, std::optional<usize> section = std::nullopt)
        : characters(test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path()),
          assets(characters) {
        if (!std::filesystem::is_regular_file(directory / "worlds.wad") ||
            !std::filesystem::is_regular_file(root / "_program/Tower.bin")) {
            SKIP("Native N64 Tower extraction is not installed");
        }
        const auto objects = readFile(directory / "objects.wad");
        map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"), objects,
                                            readFile(directory / "ipr.rom"));
        for (auto& texture : formats::decodeLegendsN64Textures(objects)) {
            map.textures.push_back({std::move(texture.image), texture.clampU, texture.clampV,
                                    texture.hasTransparency, std::move(texture.name),
                                    texture.external, texture.width, texture.height});
        }
        auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map, 1);
        REQUIRE(adapter->isTower());
        const auto sections = adapter->towerSections(map.starts);
        level =
            std::make_shared<LegendsLevel>(device, map, std::move(adapter), directory, characters);
        ClassDataSet classes;
        REQUIRE(classes.load(characters / "pdata"));
        CharacterSave save;
        save.progress().health = 500;
        save.autoAttack = false;
        std::array seen{PartyMember{0, save}};
        seen[0].save.progress().legendsProgress(LegendsPlatform::N64) = before;
        std::array party{PartyMember{0, save}};
        party[0].save.progress().legendsProgress(LegendsPlatform::N64) = after;
        level->initializeParty(party);
        const bool queued = level->announceProgress(seen, party, ending);
        if (section) {
            REQUIRE(*section < sections.size());
            arrival = sections[*section].entrance;
        } else {
            arrival = level->towerArrival(map.starts, left, party, queued);
        }
        LegendsTraversal traversal;
        traversal.open(map, 0, party[0].save, classes.stats(save.character), arrival);
        auto layout = WorldLayout::fromDecoded(
            {}, {{.kind = LocatorKind::Start, .position = traversal.start()}}, map.minBounds,
            map.maxBounds);
        LevelRef ref;
        ref.realmId = -1;
        ref.realm = "Legends";
        ref.name = "n64:tower2";
        const bool loaded = world.loadImported(device, characters, ref, std::move(layout),
                                               traversal.collision(), level);
        REQUIRE(loaded);
        config.camera.compass = false;
        REQUIRE(strings.load(test::dataDirectory() / "text", config.text.language));
        context.config = &config;
        context.strings = &strings;
        context.assets = &assets;
        context.unpackedRoot = characters;
        PlayOptions options;
        options.welcome = false;
        options.position = traversal.start();
        options.yaw = traversal.actor().yaw();
        REQUIRE(scene.open(device, context, world, party, options, {}));
    }

    GDL_NON_COPYABLE_NON_MOVABLE(CeremonyScene);
    ~CeremonyScene() { scene.close(); }

    f32 clearance(const Vec3& eye) const {
        f32 nearest = std::numeric_limits<f32>::max();
        for (const auto& face : map.collision) {
            nearest = std::min(nearest, glm::distance(eye, closestOnTriangle(eye, face.vertices)));
        }
        return nearest;
    }

    struct Watch {
        usize filmed = 0;
        usize held = 0;
        WallPasses heldPasses;
        WallPasses glidePasses;
        std::vector<WorldCamera> rests;
        std::optional<WorldCamera> settled;
    };

    Watch watch() {
        const auto* ceremony = level->adapter().towerCeremony();
        REQUIRE(ceremony);
        REQUIRE(ceremony->pending());
        const auto gameplay = level->camera();
        REQUIRE(gameplay);
        Watch result;
        bool scripted = false;
        WorldCamera previous = *gameplay;
        constexpr u32 kLongest = 60 * 30;
        for (u32 update = 0; update < kLongest && (ceremony->pending() || ceremony->active());
             ++update) {
            REQUIRE(scene.update(1.0 / 30, {}) == PlayOutcome::Running);
            if (!ceremony->active()) {
                continue;
            }
            if (scripted && ceremony->current() == nullptr && !result.settled) {
                result.settled = ceremony->camera();
            }
            scripted = scripted || ceremony->current() != nullptr;
            const WorldCamera view = ceremony->camera();
            const bool holding = view == previous;
            previous = view;
            if (view == *gameplay) {
                continue;
            }
            ++result.filmed;
            WallPasses& passes = holding ? result.heldPasses : result.glidePasses;
            if (holding) {
                ++result.held;
                if (result.rests.empty() || !(result.rests.back() == view)) {
                    result.rests.push_back(view);
                }
            }
            if (world.collision().pickSurface(view.position, ceremony->attention())) {
                ++passes.blocked;
            }
            if (clearance(view.position) < WorldCamera::kNear) {
                ++passes.crowded;
            }
        }
        REQUIRE_FALSE(ceremony->active());
        return result;
    }

    void checkHallCamera() const {
        const auto gameplay = level->camera();
        const auto attention = level->cameraAttention();
        REQUIRE(gameplay);
        REQUIRE(attention);
        const Vec3 feet = arrival ? arrival->position : map.starts.front().position;
        CHECK(std::abs(std::hypot(attention->x, attention->z) - kHallRing) < .01f);
        CHECK(std::abs(attention->y - kHallRingHeight) < .01f);
        CHECK(std::abs(std::atan2(attention->x, attention->z) - std::atan2(feet.x, feet.z)) < .01f);
        CHECK(std::abs(glm::distance(gameplay->position, *attention) - kHallDistance) < .01f);
        CHECK(std::abs(gameplay->pitch - kHallPitch) < .001f);
    }
};

LegendsProgress obelisks(u64 bits) {
    LegendsProgress result;
    result.obelisks = bits;
    return result;
}

void checkSightWithin(const CeremonyScene::Watch& watched, const WallPasses& allowance) {
    CHECK(watched.filmed > watched.held);
    CHECK(watched.held > 0);
    CHECK(watched.heldPasses.blocked == 0);
    CHECK(watched.heldPasses.crowded == 0);
    CHECK(watched.glidePasses.blocked <= allowance.blocked);
    CHECK(watched.glidePasses.crowded <= allowance.crowded);
}

bool restsAt(const CeremonyScene::Watch& watched, const Vec3& eye) {
    return std::ranges::any_of(watched.rests, [&](const WorldCamera& rest) {
        return glm::distance(rest.position, eye) < .05f;
    });
}

Vec3 orbitEye(f32 distance, f32 pitch, f32 yaw) {
    WorldCamera orbit;
    orbit.pitch = pitch;
    orbit.yaw = yaw;
    return kEntranceCentre - orbit.forward() * distance;
}
} // namespace

TEST_CASE("an N64 Tower return with a runestone rests in clear sight and its glides pass walls "
          "no more than measured",
          "[legends][tower-ceremony][tower-return][assets]") {
    for (usize count = 0; count < 13; ++count) {
        CAPTURE(count);
        LegendsProgress before = obelisks(kEveryObelisk);
        before.runestones = (u64{1} << count) - 1;
        LegendsProgress after = before;
        after.runestones = (u64{1} << (count + 1)) - 1;
        CeremonyScene fixture{before, after, false, kCastleWing};
        REQUIRE(fixture.arrival == std::nullopt);
        fixture.checkHallCamera();
        const auto watched = fixture.watch();
        checkSightWithin(watched, kRuneGlideAllowance);
        REQUIRE(watched.settled);
        CHECK(glm::distance(watched.settled->position, kCircleEye) < .05f);
    }
}

TEST_CASE("an N64 Tower return with a door, shard or window rests in clear sight and its glides "
          "pass walls no more than measured",
          "[legends][tower-ceremony][tower-return][assets]") {
    for (usize door = 0; door < LegendsTowerProgress::kDoorObelisks.size(); ++door) {
        CAPTURE(door);
        CeremonyScene fixture{
            obelisks(kEveryObelisk & ~u64{LegendsTowerProgress::kDoorObelisks[door]}),
            obelisks(kEveryObelisk), false, kCastleWing};
        REQUIRE(fixture.arrival == std::nullopt);
        checkSightWithin(fixture.watch(), kDoorGlideAllowances.at(door));
    }
    LegendsProgress shard = obelisks(kEveryObelisk);
    shard.shards = 1;
    {
        CeremonyScene fixture{obelisks(kEveryObelisk), shard, false, kCastleWing};
        REQUIRE(fixture.arrival == std::nullopt);
        checkSightWithin(fixture.watch(), kShardGlideAllowance);
    }
    LegendsProgress seen = obelisks(kEveryObelisk);
    seen.shards = 7;
    LegendsProgress window = seen;
    window.shards = 15;
    {
        CeremonyScene fixture{seen, window, false, kCastleWing};
        REQUIRE(fixture.arrival == std::nullopt);
        checkSightWithin(fixture.watch(), kWindowGlideAllowance);
    }
}

TEST_CASE("the N64 ending turns about the party and Sumner at 10 degrees from 200 to 80, then "
          "looks down on the circle at 25",
          "[legends][tower-ceremony][tower-return][ending][assets]") {
    CeremonyScene fixture{obelisks(kEveryObelisk), obelisks(kEveryObelisk), true, "hell1"};
    REQUIRE(fixture.arrival == std::nullopt);
    fixture.checkHallCamera();
    const auto watched = fixture.watch();
    checkSightWithin(watched, kEndingGlideAllowance);
    CHECK(
        restsAt(watched, orbitEye(kEndingOrbitDistance, glm::radians(10.0f), glm::radians(80.0f))));
    CHECK(restsAt(watched, kCircleEye));
}

TEST_CASE("an N64 Tower ceremony held from a wing looks through the Tower's walls",
          "[legends][tower-ceremony][tower-return][assets]") {
    const LegendsProgress before = obelisks(kEveryObelisk);
    LegendsProgress after = before;
    after.runestones = 1;
    CeremonyScene fixture{before, after, false, kCastleWing, kCastleSection};
    REQUIRE(fixture.arrival);
    CHECK(fixture.watch().heldPasses.blocked > 0);
}
