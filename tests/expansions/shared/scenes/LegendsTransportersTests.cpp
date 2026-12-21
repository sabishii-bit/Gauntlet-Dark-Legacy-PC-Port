#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsMapCatalog.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/level/LevelTransporters.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

using PadSurvey = std::map<std::string, std::vector<ImportedTransporter>>;

usize padCount(const PadSurvey& survey) {
    usize count = 0;
    for (const auto& [name, pads] : survey) {
        count += pads.size();
    }
    return count;
}

formats::LegendsMap parseMap(LegendsPlatform platform, const std::filesystem::path& directory) {
    const bool n64 = platform == LegendsPlatform::N64;
    const AssetLocator files{directory};
    const auto world = files.find(n64 ? "worlds.wad" : "worlds.rom");
    const auto models = files.find(n64 ? "objects.wad" : "objects.rom");
    REQUIRE(world);
    REQUIRE(models);
    const auto placements = files.find("ipr.rom");
    const auto modelBytes = readFile(*models);
    return n64 ? formats::LegendsMap::parseN64(readFile(*world), modelBytes,
                                               placements ? readFile(*placements)
                                                          : std::vector<u8>{})
               : formats::LegendsMap::parseDreamcast(readFile(*world), modelBytes);
}

PadSurvey surveyPads(LegendsPlatform platform) {
    PadSurvey survey;
    for (const auto& entry : legendsMaps(platform, test::dataDirectory().parent_path(), {}, {})) {
        INFO(entry.name);
        auto map = parseMap(platform, entry.directory);
        test::FakeRenderDevice device;
        const auto scene = LegendsSceneAdapter::load(device, platform, entry.directory, map, 4);
        if (scene->transporters().empty()) {
            continue;
        }
        LegendsTraversal traversal;
        traversal.open(map, 0, CharacterSave{});
        LevelTransporters pads;
        pads.bindImported(scene->transporters(), &traversal.collision());
        REQUIRE(pads.size() == scene->transporters().size());
        for (usize i = 0; i < pads.size(); ++i) {
            INFO(pads.pad(i).id);
            REQUIRE(pads.pad(i).destination);
            const auto& partner = pads.pad(*pads.pad(i).destination);
            CHECK(partner.destinationId == pads.pad(i).id);
            CHECK(traversal.collision().floorAt(partner.position, 4.0f, 10.0f));
        }
        survey[entry.name] = {scene->transporters().begin(), scene->transporters().end()};
    }
    return survey;
}

bool hasPad(std::span<const ImportedTransporter> pads, s32 id, s32 partner, f32 x, f32 z) {
    return std::ranges::any_of(pads, [&](const ImportedTransporter& pad) {
        return pad.id == id && pad.destinationId == partner &&
               pad.position.x == Approx(x).margin(.01) && pad.position.z == Approx(z).margin(.01);
    });
}

} // namespace

TEST_CASE("Every N64 Legends teleport pad has a partner with a floor to land on",
          "[legends][n64][transporters][assets]") {
    if (!std::filesystem::is_directory(test::dataDirectory().parent_path() /
                                       "assets/n64/extracted/levels")) {
        SKIP("N64 Legends extraction unavailable");
    }
    const auto survey = surveyPads(LegendsPlatform::N64);
    CHECK(padCount(survey) == 42);
    std::map<std::string, usize> counts;
    for (const auto& [name, pads] : survey) {
        counts[name] = pads.size();
    }
    CHECK(counts == std::map<std::string, usize>{{"battle3", 6},
                                                 {"castle1", 4},
                                                 {"castle4", 8},
                                                 {"ice3", 4},
                                                 {"ice4", 4},
                                                 {"secret3", 16}});
    const auto& courtyard = survey.at("castle1");
    CHECK(hasPad(courtyard, 1, 2, -70.75f, 94.25f));
    CHECK(hasPad(courtyard, 2, 1, -64.0f, 94.5f));
    CHECK(hasPad(courtyard, 3, 4, -54.75f, 87.0f));
    CHECK(hasPad(courtyard, 4, 3, -47.75f, 87.25f));
}

TEST_CASE("The Dreamcast Castle Courtyard's transporters pair as Dark Legacy's do",
          "[legends][dreamcast][transporters][assets]") {
    if (!std::filesystem::is_directory(test::dataDirectory().parent_path() /
                                       "assets/dreamcast/extracted/native/levels")) {
        SKIP("Dreamcast Legends extraction unavailable");
    }
    const auto survey = surveyPads(LegendsPlatform::Dreamcast);
    CHECK(padCount(survey) == 4);
    REQUIRE(survey.contains("levela1"));
    const auto& courtyard = survey.at("levela1");
    CHECK(courtyard.size() == 4);
    CHECK(hasPad(courtyard, 1, 2, -71.23f, 98.79f));
    CHECK(hasPad(courtyard, 2, 1, -64.37f, 95.18f));
    CHECK(hasPad(courtyard, 3, 4, -86.61f, 92.66f));
    CHECK(hasPad(courtyard, 4, 3, -79.22f, 92.64f));
    for (const auto& pad : courtyard) {
        CHECK(pad.radius == Approx(1.6f));
        CHECK(pad.height == Approx(2.0f));
    }
}

TEST_CASE("A Legends level sounds its own game's transporter cue",
          "[legends][transporters][audio][assets]") {
    const auto data = test::dataDirectory().parent_path();
    const auto characters = test::assetOrSkip("PLAYERS").parent_path();
    const bool dreamcast = GENERATE(false, true);
    const auto directory = dreamcast ? data / "assets/dreamcast/extracted/native/levels/levela1"
                                     : data / "assets/n64/extracted/levels/castle1";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Legends extraction unavailable");
    }
    if (!dreamcast && !GDL_LEGENDS_AUDIO) {
        SKIP("Native MusyX audio is disabled in this build");
    }
    const auto platform = dreamcast ? LegendsPlatform::Dreamcast : LegendsPlatform::N64;
    auto map = parseMap(platform, directory);
    const auto objects = readFile(directory / (dreamcast ? "objects.rom" : "objects.wad"));
    if (dreamcast) {
        map.textures =
            formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
    } else {
        for (auto& texture : formats::decodeLegendsN64Textures(objects, {})) {
            map.textures.push_back({std::move(texture.image), texture.clampU, texture.clampV,
                                    texture.hasTransparency, std::move(texture.name),
                                    texture.external, texture.width, texture.height});
        }
    }
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, platform, directory, map);
    LegendsLevel level(device, map, std::move(adapter), directory, characters);
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    const Vec3 listener{10000};
    level.playSounds(output, listener);
    level.playSounds(output, listener);
    const usize before = output.voiceCount();
    level.playTransporterSound();
    level.playSounds(output, listener);
    CHECK(output.voiceCount() == before + 1);
    level.stopSounds();
}
