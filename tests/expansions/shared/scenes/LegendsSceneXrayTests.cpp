#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/Party.h"
#include "game/combat/PowerupFlags.h"
#include "game/level/Chests.h"

namespace {
using namespace gdl;
using namespace gdl::game;

using Chest = LegendsSceneAdapter::ChestContents;

std::filesystem::path levelDirectory(LegendsPlatform platform, std::string_view name) {
    const auto data = test::dataDirectory().parent_path();
    return platform == LegendsPlatform::N64
               ? data / "assets/n64/extracted/levels" / name
               : data / "assets/dreamcast/extracted/native/levels" / name;
}

formats::LegendsMap parseLevel(LegendsPlatform platform, const std::filesystem::path& directory) {
    const bool n64 = platform == LegendsPlatform::N64;
    const AssetLocator files{directory};
    const auto world = files.find(n64 ? "worlds.wad" : "worlds.rom");
    const auto models = files.find(n64 ? "objects.wad" : "objects.rom");
    REQUIRE(world);
    REQUIRE(models);
    const auto placements = files.find("ipr.rom");
    const auto modelBytes = readFile(*models);
    auto map =
        n64 ? formats::LegendsMap::parseN64(readFile(*world), modelBytes,
                                            placements ? readFile(*placements) : std::vector<u8>{})
            : formats::LegendsMap::parseDreamcast(readFile(*world), modelBytes);
    if (const auto pixels = files.find("textures.rom"); !n64 && pixels) {
        map.textures = formats::decodeLegendsDreamcastTextures(modelBytes, readFile(*pixels));
    }
    return map;
}

struct Level {
    test::FakeRenderDevice device;
    std::filesystem::path directory;
    formats::LegendsMap map;
    std::unique_ptr<LegendsSceneAdapter> scene;

    Level(LegendsPlatform platform, std::string_view name)
        : directory(levelDirectory(platform, name)) {
        if (!std::filesystem::is_directory(directory)) {
            SKIP("Legends extraction unavailable");
        }
        map = parseLevel(platform, directory);
        scene = LegendsSceneAdapter::load(device, platform, directory, map);
    }
};

std::optional<Chest> chestAt(const LegendsSceneAdapter& scene, u32 nativeIndex) {
    for (const auto& chest : scene.chestContents()) {
        if (chest.nativeIndex == nativeIndex) {
            return chest;
        }
    }
    return std::nullopt;
}

std::optional<LegendsContainerTarget> rollingChest(const LegendsSceneAdapter& scene) {
    for (const auto& chest : scene.chestContents()) {
        if (!chest.interactive || !chest.shown || chest.state != LegendsContainer::State::Closed ||
            chest.pickups.size() + chest.deaths < 2 || !chest.upcoming) {
            continue;
        }
        for (const auto& target : scene.containerTargets()) {
            if (target.nativeIndex == chest.nativeIndex) {
                return target;
            }
        }
    }
    return std::nullopt;
}

PlayerActor opener(const Vec3& feet, s32 keys, bool xray) {
    CharacterSave save;
    save.progress().inventory.keys = keys;
    if (xray) {
        save.progress().inventory.powerups[0] =
            PowerupSlot{30, powerup::kSpecial, 0, powerup::kXRay, true};
    }
    PlayerActor actor;
    actor.spawn(0, save, nullptr, feet, 0);
    return actor;
}

void watchRollingChest(LegendsPlatform platform, std::string_view name, f32 step) {
    Level looked(platform, name);
    Level unseen(platform, name);
    const auto target = rollingChest(*looked.scene);
    REQUIRE(target);
    const std::array party{ChestVisitor{target->base, 1, 0, true}};
    const std::array blind{ChestVisitor{target->base, 1, 0, false}};
    CHECK(looked.scene->seeThrough(blind) == 0);
    CHECK(looked.scene->seeThrough(party) == 1);
    auto chest = chestAt(*looked.scene, target->nativeIndex);
    REQUIRE(chest);
    REQUIRE(chest->revealed);
    CHECK(chest->revealed == chest->upcoming);
    REQUIRE(chest->preview);
    const usize preview = *chest->preview;
    CHECK(chest->shellOpacity == Chests::kXrayShellAlpha);
    const auto anchor = looked.scene->blendedFixtureAnchor(preview);
    REQUIRE(anchor);
    CHECK(glm::distance(*anchor, target->base) < 1);
    CHECK(glm::length(Vec3{looked.scene->fixture(preview).transform()[0]}) ==
          Catch::Approx(Chests::kPreviewScale));
    CHECK(looked.scene->seeThrough(party) == 0);
    CHECK(looked.scene->seeThrough(blind) == 0);
    chest = chestAt(*looked.scene, target->nativeIndex);
    CHECK_FALSE(chest->revealed);
    CHECK_FALSE(chest->preview);
    CHECK(chest->shellOpacity == 1);
    CHECK_FALSE(looked.scene->blendedFixtureAnchor(preview));
    CHECK(looked.scene->seeThrough(party) == 1);
    std::set<u16> shown;
    for (s32 tick = 0; tick < 400; ++tick) {
        looked.scene->update(step);
        unseen.scene->update(step);
        CHECK(looked.scene->seeThrough(party) == 0);
        const auto now = chestAt(*looked.scene, target->nativeIndex);
        const auto twin = chestAt(*unseen.scene, target->nativeIndex);
        REQUIRE(now->revealed);
        CHECK(now->revealed == now->upcoming);
        CHECK(now->upcoming == twin->upcoming);
        shown.insert(*now->revealed);
    }
    CHECK(shown.size() > 1);
    const auto last = chestAt(*looked.scene, target->nativeIndex)->revealed;
    auto first = opener(target->base, 2, true);
    auto second = opener(target->base, 2, false);
    (void)looked.scene->collect(first, 1, false);
    (void)unseen.scene->collect(second, 1, false);
    const auto opened = chestAt(*looked.scene, target->nativeIndex);
    const auto twin = chestAt(*unseen.scene, target->nativeIndex);
    REQUIRE(opened->state != LegendsContainer::State::Closed);
    CHECK(opened->given == last);
    CHECK(twin->given == last);
    CHECK_FALSE(opened->revealed);
    CHECK(opened->shellOpacity == 1);
    (void)looked.scene->seeThrough(party);
    CHECK_FALSE(chestAt(*looked.scene, target->nativeIndex)->revealed);
}

void countLevelReveals(LegendsPlatform platform, std::string_view name, bool ownCue) {
    test::FakeRenderDevice device;
    const auto directory = levelDirectory(platform, name);
    const auto characters = test::assetOrSkip("PLAYERS").parent_path();
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Legends extraction unavailable");
    }
    auto map = parseLevel(platform, directory);
    auto adapter = LegendsSceneAdapter::load(device, platform, directory, map);
    const auto target = rollingChest(*adapter);
    REQUIRE(target);
    LegendsLevel level(device, map, std::move(adapter), directory, characters);
    auto wearer = opener(target->base, 0, true);
    const std::array members{PartyMember{0, wearer.save()}};
    level.initializeParty(members, 0);
    std::array<PlayerActor*, 1> party{&wearer};
    level.updateParty(party, 1.0f / 60, false);
    CHECK(level.takeXrayReveals() == 1);
    CHECK(level.takeXrayReveals() == 0);
    level.updateParty(party, 1.0f / 60, false);
    CHECK(level.takeXrayReveals() == 0);
    CHECK(chestAt(level.adapter(), target->nativeIndex)->revealed);
    CHECK(level.playXrayCue() == ownCue);
    wearer.save().progress().inventory.powerups[0] = {};
    level.updateParty(party, 1.0f / 60, false);
    CHECK_FALSE(chestAt(level.adapter(), target->nativeIndex)->revealed);
    CHECK(level.takeXrayReveals() == 0);
}

} // namespace

TEST_CASE("An N64 X-Ray wearer sees the roll a selector chest would open to, and opening it "
          "gives that roll",
          "[legends][n64][containers][xray][assets]") {
    watchRollingChest(LegendsPlatform::N64, "battle1", 1.0f / 30);
}

TEST_CASE("A Dreamcast X-Ray wearer sees the pick a chest would open to, and opening it gives "
          "that pick",
          "[legends][dreamcast][containers][xray][assets]") {
    watchRollingChest(LegendsPlatform::Dreamcast, "levelc1", 1.0f / 30);
}

TEST_CASE("An N64 level counts the chests its X-Ray newly shows and leaves their cue to "
          "Dark Legacy's S_XRAY",
          "[legends][n64][containers][xray][assets]") {
    countLevelReveals(LegendsPlatform::N64, "battle1", false);
}

TEST_CASE("A Dreamcast level counts the chests its X-Ray newly shows and sounds its own S_XRAY",
          "[legends][dreamcast][containers][xray][assets]") {
    countLevelReveals(LegendsPlatform::Dreamcast, "levelc1", true);
}

TEST_CASE("A level without chests shows nothing through X-Ray and leaves the N64 cue to Dark "
          "Legacy",
          "[legends][n64][xray]") {
    const auto missing = test::scratchDirectory("legends-n64-xray");
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    formats::LegendsMapObject object;
    object.mesh.vertices = {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 0, 1}}};
    object.mesh.parts.push_back({0, 0, {0, 1, 2}});
    map.objects.push_back(std::move(object));
    LegendsLevel level(device, map, std::make_unique<LegendsSceneAdapter>(),
                       missing / "levels/castle1", missing);
    REQUIRE(level.platform() == LegendsPlatform::N64);
    auto wearer = opener(Vec3{0}, 0, true);
    std::array<PlayerActor*, 1> party{&wearer};
    level.updateParty(party, 1.0f / 60, false);
    CHECK(level.takeXrayReveals() == 0);
    CHECK_FALSE(level.playXrayCue());
    CHECK(kDreamcastXraySound == 0x4aU);
}
