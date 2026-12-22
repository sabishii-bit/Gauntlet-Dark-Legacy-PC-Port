#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/scenes/LegendsMapCatalog.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "game/combat/PowerupFlags.h"

namespace {
using namespace gdl;
using namespace gdl::game;

using ChestKey = std::pair<std::string, u32>;

struct ChestSurvey {
    usize levels = 0;
    usize chests = 0;
    std::vector<ChestKey> shut;
    std::vector<ChestKey> speedBoots;
    std::vector<ChestKey> deaths;
};

ChestSurvey surveyChests(LegendsPlatform platform) {
    ChestSurvey survey;
    const auto root = test::dataDirectory().parent_path();
    const bool n64 = platform == LegendsPlatform::N64;
    for (const auto& entry : legendsMaps(platform, root, {}, {})) {
        INFO(entry.name);
        const AssetLocator files{entry.directory};
        const auto world = files.find(n64 ? "worlds.wad" : "worlds.rom");
        const auto models = files.find(n64 ? "objects.wad" : "objects.rom");
        REQUIRE(world);
        REQUIRE(models);
        const auto placements = files.find("ipr.rom");
        const auto modelBytes = readFile(*models);
        auto map = n64 ? formats::LegendsMap::parseN64(readFile(*world), modelBytes,
                                                       placements ? readFile(*placements)
                                                                  : std::vector<u8>{})
                       : formats::LegendsMap::parseDreamcast(readFile(*world), modelBytes);
        if (const auto pixels = files.find("textures.rom"); !n64 && pixels) {
            map.textures = formats::decodeLegendsDreamcastTextures(modelBytes, readFile(*pixels));
        }
        test::FakeRenderDevice device;
        const auto scene = LegendsSceneAdapter::load(device, platform, entry.directory, map, 4);
        ++survey.levels;
        for (const auto& chest : scene->chestContents()) {
            INFO(chest.nativeIndex);
            ++survey.chests;
            CHECK(chest.state == LegendsContainer::State::Closed);
            if (!chest.interactive) {
                survey.shut.emplace_back(entry.name, chest.nativeIndex);
                continue;
            }
            CHECK(chest.unfilled == 0);
            CHECK(chest.unseen == 0);
            CHECK(chest.pickups.size() + chest.deaths > 0);
            if (chest.deaths > 0) {
                survey.deaths.emplace_back(entry.name, chest.nativeIndex);
            }
            for (const usize pickup : chest.pickups) {
                REQUIRE(pickup < scene->pickups().size());
                const auto& offered = scene->pickups()[pickup];
                CHECK((offered.offer.kind != 0 || offered.award.has_value()));
                if (offered.offer.kind == powerup::kSpeed) {
                    survey.speedBoots.emplace_back(entry.name, chest.nativeIndex);
                }
            }
        }
    }
    return survey;
}

} // namespace

TEST_CASE("Every chest of the N64 Legends levels opens to an item or Death",
          "[legends][n64][containers][assets]") {
    if (!std::filesystem::is_directory(test::dataDirectory().parent_path() /
                                       "assets/n64/extracted/levels")) {
        SKIP("N64 Legends extraction unavailable");
    }
    const auto survey = surveyChests(LegendsPlatform::N64);
    CHECK(survey.levels == 34);
    CHECK(survey.chests == 411);
    CHECK(survey.shut.empty());
    const std::set<ChestKey> speedBoots{survey.speedBoots.begin(), survey.speedBoots.end()};
    CHECK(speedBoots.contains({"mount3", 41}));
    CHECK(speedBoots.contains({"town3", 23}));
}

TEST_CASE("Every chest of the Dreamcast Legends levels opens to an item or Death",
          "[legends][dreamcast][containers][assets]") {
    if (!std::filesystem::is_directory(test::dataDirectory().parent_path() /
                                       "assets/dreamcast/extracted/native/levels")) {
        SKIP("Dreamcast Legends extraction unavailable");
    }
    const auto survey = surveyChests(LegendsPlatform::Dreamcast);
    const std::set<ChestKey> holdingDeath{
        {"levela1", 343}, {"levela1", 347}, {"levela1", 357}, {"levela3", 212}, {"levela3", 216},
        {"levela4", 263}, {"levela4", 268}, {"levela6", 169}, {"levela6", 176}, {"levelb2", 18},
        {"levelb2", 21},  {"levelb3", 34},  {"levelb3", 37},  {"levelb3", 43},  {"levelb3", 47},
        {"levelb4", 40},  {"levelb5", 44},  {"levelb5", 59},  {"levelb5", 66},  {"levelc1", 120},
        {"levelc1", 124}, {"levelc2", 418}, {"levelc2", 429}, {"levelc2", 431}, {"levelc3", 381},
        {"levelc3", 387}, {"levelc3", 390}, {"levelc4", 308}, {"levelc4", 325}, {"levelc4", 327},
        {"leveld1", 254}, {"leveld1", 264}, {"leveld2", 278}, {"leveld2", 284}, {"leveld2", 290},
        {"leveld3", 313}, {"leveld4", 299}, {"leveld4", 318}, {"levelg1", 45},  {"levelg4", 302},
        {"levelh1", 239}, {"levelh2", 195}, {"levelh4", 161}, {"levelh6", 234},
    };
    CHECK(holdingDeath.size() == 44);
    CHECK(survey.chests == 495);
    CHECK(survey.shut.empty());
    CHECK(std::set<ChestKey>{survey.deaths.begin(), survey.deaths.end()} == holdingDeath);
    CHECK(survey.deaths.size() == holdingDeath.size());
}
