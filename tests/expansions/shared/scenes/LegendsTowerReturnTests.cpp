#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/SpecialMembers.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/shared/level/LegendsTowerSections.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/characters/Progression.h"
#include "game/context/GameServices.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

formats::LegendsMap n64Tower(const std::filesystem::path& directory) {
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

formats::LegendsMap dreamcastTower(const std::filesystem::path& directory) {
    const auto models = readFile(directory / "objects.rom");
    auto map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), models);
    map.textures =
        formats::decodeLegendsDreamcastTextures(models, readFile(directory / "textures.rom"));
    return map;
}

f32 flatDistance(const Vec3& a, const Vec3& b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

/** Every section of a tower: a party can stand at its entrance, and the promotion laid out
 * for a party standing there has its wizard on floor, before the party, both in clear sight
 * of a view that looks their way. */
void checkSections(const formats::LegendsMap& map, std::span<const LegendsTowerSection> sections) {
    constexpr Vec3 kChest{0, 3, 0};
    for (usize i = 0; i < sections.size(); ++i) {
        CAPTURE(i);
        LegendsTraversal arrival;
        arrival.open(map, 0, CharacterSave{}, nullptr, sections[i].entrance);
        const Vec3 party = arrival.start();
        // The party stands where the tower puts it, not at a fallback elsewhere.
        CHECK(flatDistance(party, sections[i].entrance.position) < 0.01f);
        const WorldCollision& collision = arrival.collision();
        const auto stage = legendsPromotionStage(sections, party, collision);
        REQUIRE(stage);
        CHECK(collision.floorAt(stage->apparition, 1, 1).has_value());
        CHECK(flatDistance(stage->apparition, party) >= 3);
        CHECK_FALSE(collision.pickSurface(party + kChest, stage->apparition + kChest));
        CHECK_FALSE(collision.pickSurface(stage->view.position, party + kChest));
        CHECK_FALSE(collision.pickSurface(stage->view.position, stage->apparition + kChest));
        // The view looks at them from above, the wizard beyond the party and turned to it.
        const Vec3 forward = stage->view.forward();
        CHECK(glm::dot(forward, glm::normalize(party + kChest - stage->view.position)) > 0.9f);
        CHECK(glm::dot(forward, glm::normalize(stage->apparition + kChest - stage->view.position)) >
              0.9f);
        CHECK(stage->view.position.y > party.y + 3);
        CHECK(glm::distance(stage->view.position, stage->apparition) >
              glm::distance(stage->view.position, party));
        const Vec3 facing{std::sin(stage->yaw), 0, std::cos(stage->yaw)};
        CHECK(glm::dot(facing, party - stage->apparition) > 0);
    }
}

TEST_CASE("the N64 Tower stands a returning party in its wing and awards promotions there",
          "[legends][tower-return][promotion][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    auto map = n64Tower(directory);
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map);
    REQUIRE(adapter->isTower());
    const auto sections = adapter->towerSections(map.starts);
    // The hall's entrance, then the castle's, mountain's, town's, ice's and battlefield's.
    REQUIRE(sections.size() == 6);
    CHECK(sections[0].entrance.position == map.starts.front().position);
    CHECK(sections[1].entrance.position == Vec3{90, 2, -52});
    CHECK(sections[5].entrance.position == Vec3{0, -5, 104});

    LegendsProgress held;
    held.obelisks = ~u64{0};
    constexpr std::array<std::string_view, 5> kWings{"castle1", "mount3", "town2", "ice5",
                                                     "battle1"};
    for (usize wing = 0; wing < kWings.size(); ++wing) {
        CAPTURE(kWings[wing]);
        CHECK(adapter->towerSection(kWings[wing], held) == wing + 1);
    }
    // The underworld and the cathedral are entered from the hall and come back to it.
    CHECK(adapter->towerSection("hell1", held) == 0);
    CHECK(adapter->towerSection("boss1", held) == 0);
    CHECK(adapter->towerSection("tower2", held) == 0);
    // A wing whose door has shut on the party is not come back to.
    CHECK(adapter->towerSection("castle1", LegendsProgress{}) == 0);
    CHECK(adapter->towerSection("mount1", LegendsProgress{}) == 2);

    checkSections(map, sections);
}

TEST_CASE("the Dreamcast Tower stands a returning party in its wing and awards promotions there",
          "[legends][tower-return][promotion][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native/levels/levelt1";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Dreamcast extraction is not installed");
    }
    auto map = dreamcastTower(directory);
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map);
    REQUIRE(adapter->isTower());
    const auto sections = adapter->towerSections(map.starts);
    // The hall's entrance and five wings', each with the entrance camera of its number.
    REQUIRE(map.starts.size() == 6);
    REQUIRE(sections.size() == 6);
    for (usize i = 0; i < sections.size(); ++i) {
        CAPTURE(i);
        CHECK(sections[i].entrance.position == map.starts[i].position);
        REQUIRE(sections[i].eye);
        CHECK(sections[i].eye->y > sections[i].entrance.position.y);
    }

    LegendsProgress held;
    held.obelisks = ~u64{0};
    held.shards = ~u64{0};
    held.runestones = ~u64{0};
    // The mountain's wing, the castle's and town's, the battlefield's, the desert's, the
    // forest's.
    CHECK(adapter->towerSection("levelb1", held) == 1);
    CHECK(adapter->towerSection("levela1", held) == 2);
    CHECK(adapter->towerSection("levelg1", held) == 2);
    CHECK(adapter->towerSection("levelh1", held) == 3);
    CHECK(adapter->towerSection("levelc1", held) == 4);
    CHECK(adapter->towerSection("leveld1", held) == 5);
    // The temple and the underworld are entered from the hall and come back to it, as a
    // wing's last stage does.
    CHECK(adapter->towerSection("levele1", held) == 0);
    CHECK(adapter->towerSection("levelf1", held) == 0);
    CHECK(adapter->towerSection("levelb6", held) == 0);
    CHECK(adapter->towerSection("levela1", LegendsProgress{}) == 0);
    CHECK(adapter->towerSection("levelb1", LegendsProgress{}) == 1);
    const auto arrival = adapter->towerArrival(map.starts, "levelb1", held, false);
    REQUIRE(arrival);
    CHECK(arrival->position == sections[1].entrance.position);
    adapter->queueTowerCeremonies(LegendsProgress{}, held, true);
    CHECK(adapter->towerCeremony() == nullptr);

    checkSections(map, sections);
}

/** A Legends tower open in the play scene for a lone character of the thirtieth level come
 * back to one of its sections, owed that level's promotion unless told otherwise. */
struct ReturnScene {
    static constexpr s32 kEarned = 30;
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
    Vec3 arrival{0};

    ReturnScene(LegendsPlatform platform, const std::filesystem::path& directory, usize section,
                bool owed = true)
        : characters(test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path()),
          assets(characters) {
        map = platform == LegendsPlatform::N64 ? n64Tower(directory) : dreamcastTower(directory);
        auto adapter = LegendsSceneAdapter::load(device, platform, directory, map, 1);
        const auto sections = adapter->towerSections(map.starts);
        REQUIRE(section < sections.size());
        level =
            std::make_shared<LegendsLevel>(device, map, std::move(adapter), directory, characters);
        ClassDataSet classes;
        REQUIRE(classes.load(characters / "pdata"));
        CharacterSave save;
        save.progress().health = 500;
        save.progress().experience = levelExperience(kEarned);
        save.progress().promotedLevel = owed ? kEarned - 1 : kEarned;
        const std::array party{PartyMember{0, save}};
        level->initializeParty(party);
        LegendsTraversal traversal;
        traversal.open(map, 0, save, classes.stats(save.character), sections[section].entrance);
        arrival = traversal.start();
        auto layout = WorldLayout::fromDecoded(
            {}, {{.kind = LocatorKind::Start, .position = arrival}}, map.minBounds, map.maxBounds);
        LevelRef ref;
        ref.realmId = -1;
        ref.realm = "Legends";
        ref.name = "tower";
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
        options.position = arrival;
        options.yaw = traversal.actor().yaw();
        REQUIRE(scene.open(device, context, world, party, options, {}));
    }

    GDL_NON_COPYABLE_NON_MOVABLE(ReturnScene);
    ~ReturnScene() { scene.close(); }

    /** Runs the scene until its promotions are over, and says whether the view was the
     * ceremony's own while they ran. */
    bool watchPromotion() {
        const WorldCamera view = scene.travel().promotion().camera().value_or(WorldCamera{});
        bool shown = false;
        constexpr u32 kLongest = 3600;
        for (u32 tick = 0; tick < kLongest && scene.travel().promotion().active(); ++tick) {
            REQUIRE(scene.update(1.0 / 60, {}) == PlayOutcome::Running);
            shown = shown || (scene.travel().promotion().active() &&
                              scene.cameras().simulationCamera() == view);
        }
        return shown;
    }
};

void checkPromotion(LegendsPlatform platform, const std::filesystem::path& directory,
                    usize section) {
    ReturnScene f(platform, directory, section);
    // The scene lays the ceremony out where the party stands, with the base tower's wizard.
    REQUIRE(f.scene.travel().promotion().active());
    const auto stage = f.level->promotionStage(f.arrival, f.world.collision());
    REQUIRE(stage);
    REQUIRE(f.scene.travel().promotion().camera());
    CHECK(glm::distance(f.scene.travel().promotion().camera()->position, stage->view.position) <
          0.5f);
    CHECK(glm::distance(Vec3{f.scene.travel().promotion().wizardTransform()[3]},
                        stage->apparition) < 0.5f);
    CHECK(f.scene.travel().promotion().tree() != nullptr);
    CHECK(f.scene.liveSave(0)->progress().promotedLevel == ReturnScene::kEarned - 1);
    CHECK_FALSE(f.scene.canPause(0));

    CHECK(f.watchPromotion());
    // The award is given and play goes back to the tower's own view.
    REQUIRE_FALSE(f.scene.travel().promotion().active());
    CHECK(f.scene.liveSave(0)->progress().promotedLevel == ReturnScene::kEarned);
    CHECK_FALSE(f.scene.liveSave(0)->progress().promotionPending());
    REQUIRE(f.scene.update(1.0 / 60, {}) == PlayOutcome::Running);
    CHECK(glm::distance(f.scene.cameras().simulationCamera().position, stage->view.position) > 1);
}

TEST_CASE("a party come back to the N64 Tower owed a promotion is awarded it there",
          "[legends][tower-return][promotion][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    // The hall, and the castle's wing.
    checkPromotion(LegendsPlatform::N64, directory, 0);
    checkPromotion(LegendsPlatform::N64, directory, 1);
}

TEST_CASE("a party come back to the Dreamcast Tower owed a promotion is awarded it there",
          "[legends][tower-return][promotion][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native/levels/levelt1";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Dreamcast extraction is not installed");
    }
    // The hall, and the mountain's wing.
    checkPromotion(LegendsPlatform::Dreamcast, directory, 0);
    checkPromotion(LegendsPlatform::Dreamcast, directory, 1);
}

TEST_CASE("a party owed nothing comes back to a Legends tower without a ceremony",
          "[legends][tower-return][promotion][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    const ReturnScene f(LegendsPlatform::N64, directory, 1, false);
    CHECK_FALSE(f.scene.travel().promotion().active());
    CHECK_FALSE(f.scene.travel().promotion().camera());
    CHECK(f.scene.travel().promotion().tree() == nullptr);
}

TEST_CASE("the N64 Tower stands a party come back to a ceremony at its entrance, not in a wing",
          "[legends][tower-return][tower-ceremony][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    auto map = n64Tower(directory);
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map);
    const auto sections = adapter->towerSections(map.starts);
    REQUIRE(sections.size() == 6);
    LegendsProgress held;
    held.obelisks = ~u64{0};
    constexpr std::array<std::string_view, 5> kWings{"castle1", "mount3", "town2", "ice5",
                                                     "battle1"};
    for (usize wing = 0; wing < kWings.size(); ++wing) {
        CAPTURE(kWings[wing]);
        const auto arrival = adapter->towerArrival(map.starts, kWings[wing], held, false);
        REQUIRE(arrival);
        CHECK(arrival->position == sections[wing + 1].entrance.position);
        CHECK_FALSE(adapter->towerArrival(map.starts, kWings[wing], held, true));
    }
    CHECK_FALSE(adapter->towerArrival(map.starts, "hell1", held, false));
    CHECK_FALSE(adapter->towerArrival(map.starts, "castle1", LegendsProgress{}, false));
}

TEST_CASE("the N64 Tower queues a ceremony for a new runestone, door, shard or its ending only",
          "[legends][tower-return][tower-ceremony][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    auto map = n64Tower(directory);
    test::FakeRenderDevice device;
    const auto queued = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map);
    REQUIRE(queued->towerCeremony());
    CHECK_FALSE(queued->towerCeremony()->pending());
    const auto pieces = [](u64 runestones, u64 shards, u64 obelisks) {
        LegendsProgress result;
        result.runestones = runestones;
        result.shards = shards;
        result.obelisks = obelisks;
        return result;
    };
    struct Return {
        LegendsProgress before;
        LegendsProgress after;
        bool ending = false;
        bool pending = false;
    };
    const std::array<Return, 12> returns{{
        {pieces(0, 0, 0), pieces(0, 0, 0), false, false},
        {pieces(1, 1, 0xff), pieces(1, 1, 0xff), false, false},
        {pieces(0, 0, 0), pieces(1, 0, 0), false, true},
        {pieces(0x7ff, 0, 0), pieces(0xfff, 0, 0), false, true},
        {pieces(0xfff, 0, 0), pieces(0x1fff, 0, 0), false, true},
        {pieces(0, 0, 0x03), pieces(0, 0, 0x07), false, true},
        {pieces(0, 0, 0x01), pieces(0, 0, 0x03), false, false},
        {pieces(0, 0, 0), pieces(0, 1, 0), false, true},
        {pieces(0, 7, 0), pieces(0, 15, 0), false, true},
        {pieces(0, 0, 0), pieces(0, 0, 0), true, true},
        {pieces(1, 1, 0xff), pieces(1, 1, 0xff), true, true},
        {pieces(1, 0, 0), pieces(0, 0, 0), false, false},
    }};
    for (usize i = 0; i < returns.size(); ++i) {
        CAPTURE(i);
        const auto& [before, after, ending, pending] = returns[i];
        queued->queueTowerCeremonies(before, after, ending);
        CHECK(queued->towerCeremony()->pending() == pending);
    }
}

TEST_CASE("an N64 Tower return stands at the entrance exactly when it has queued a ceremony",
          "[legends][tower-return][tower-ceremony][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Native N64 Tower extraction is not installed");
    }
    const auto characters = test::assetOrSkip("PDATA/WAR.WAD").parent_path().parent_path();
    auto map = n64Tower(directory);
    test::FakeRenderDevice device;
    const auto level = std::make_shared<LegendsLevel>(
        device, map, LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map, 1),
        directory, characters);
    const auto castle = level->adapter().towerSections(map.starts).at(1).entrance.position;
    const auto member = [](u64 runestones, bool fallen) {
        PartyMember result{0, CharacterSave{}};
        auto& progress = result.save.progress().legendsProgress(LegendsPlatform::N64);
        progress.runestones = runestones;
        progress.obelisks = 0xff;
        result.fallen = fallen;
        return result;
    };
    struct Return {
        PartyMember before;
        PartyMember after;
        bool ending = false;
        bool pending = false;
    };
    const std::array<Return, 5> returns{{
        {member(0, false), member(1, false), false, true},
        {member(1, false), member(1, false), false, false},
        {member(0, true), member(1, true), false, false},
        {member(1, false), member(1, false), true, true},
        {member(0, true), member(1, true), true, true},
    }};
    for (usize i = 0; i < returns.size(); ++i) {
        CAPTURE(i);
        const auto& [before, after, ending, pending] = returns[i];
        const std::array seen{before};
        const std::array party{after};
        level->initializeParty(party);
        const bool queued = level->announceProgress(seen, party, ending);
        CHECK(queued == pending);
        REQUIRE(level->adapter().towerCeremony());
        CHECK(level->adapter().towerCeremony()->pending() == pending);
        const auto arrival = level->towerArrival(map.starts, "castle1", party, queued);
        if (pending || after.fallen) {
            CHECK_FALSE(arrival);
        } else {
            REQUIRE(arrival);
            CHECK(arrival->position == castle);
        }
        if (pending && !after.fallen) {
            const auto wing = level->towerArrival(map.starts, "castle1", party, false);
            REQUIRE(wing);
            CHECK(wing->position == castle);
        }
    }
}

} // namespace
