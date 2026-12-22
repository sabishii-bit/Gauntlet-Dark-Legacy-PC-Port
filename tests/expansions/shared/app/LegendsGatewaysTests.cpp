#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastScene.h"
#include "expansions/shared/app/LegendsGateways.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "game/online/ExpansionStages.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr u8 kN64 = static_cast<u8>(LegendsPlatform::N64);
constexpr u8 kDreamcast = static_cast<u8>(LegendsPlatform::Dreamcast);

/** A small native file at `path`, or an empty one, its folders made. */
void fixture(const std::filesystem::path& path, std::string_view bytes = "native fixture") {
    std::filesystem::create_directories(path.parent_path());
    writeTextFile(path, bytes);
}

/** What an N64 extraction holds of its tower beyond the tower's world and objects. */
struct N64Parts {
    bool program = true; ///< _program/game.bin, whose stage table names the tower
    bool tables = true;  ///< _program/Tower.bin, the tower's own code with Sumner's menu
};

void n64At(const std::filesystem::path& extracted, N64Parts parts = {}) {
    fixture(extracted / "levels/tower2/worlds.wad");
    fixture(extracted / "levels/tower2/objects.wad");
    if (parts.program) {
        fixture(extracted / "_program/game.bin");
    }
    if (parts.tables) {
        fixture(extracted / "_program/Tower.bin");
    }
}

void dreamcastAt(const std::filesystem::path& extracted, bool textures = true) {
    const auto tower = extracted / "native/levels/levelt1";
    fixture(tower / "worlds.rom");
    fixture(tower / "objects.rom");
    if (textures) {
        fixture(tower / "textures.rom");
    }
}

/** The towers offered to a game installed in `install`, its data in `install/Gauntlet`. */
std::vector<GatewayWorld> worldsOf(const std::filesystem::path& install) {
    return legendsGatewayWorlds(install / "Gauntlet", install / "bin", install / "working");
}

/** Whether the N64's tower, then the Dreamcast's, is usable. */
std::vector<bool> usable(const std::vector<GatewayWorld>& worlds) {
    std::vector<bool> result;
    result.reserve(worlds.size());
    for (const GatewayWorld& world : worlds) {
        result.push_back(world.usable);
    }
    return result;
}

/** The tower Sumner's gateway to `world` leads to in a game installed in `install`. */
std::optional<LegendsGatewayTower> towerOf(const std::filesystem::path& install, u8 world) {
    return legendsGatewayTower(world, install / "Gauntlet", install / "bin", install / "working");
}

/** A tower's folder name as the campaign's stage tables spell it. */
std::string folderOf(const LegendsGatewayTower& tower) {
    std::string name = paths::utf8(tower.directory.filename());
    std::ranges::transform(name, name.begin(), [](unsigned char letter) {
        return static_cast<char>(std::tolower(letter));
    });
    return name;
}

/** Each world's tower is found exactly when the world is usable, in its own campaign's folder. */
void checkTowers(const std::filesystem::path& install, const std::vector<bool>& expected) {
    const auto n64 = towerOf(install, kN64);
    const auto dreamcast = towerOf(install, kDreamcast);
    CHECK(n64.has_value() == expected[0]);
    CHECK(dreamcast.has_value() == expected[1]);
    if (n64) {
        CHECK(n64->platform == LegendsPlatform::N64);
        CHECK(folderOf(*n64) == "tower2");
    }
    if (dreamcast) {
        CHECK(dreamcast->platform == LegendsPlatform::Dreamcast);
        CHECK(folderOf(*dreamcast) == "levelt1");
    }
}
} // namespace

TEST_CASE("a GameCube-only installation is offered both Legends towers, neither usable",
          "[legends][gateways]") {
    const auto install = test::scratchDirectory("legends-gateways-none");
    std::filesystem::create_directories(install / "Gauntlet");
    const auto worlds = worldsOf(install);
    REQUIRE(worlds.size() == 2);
    CHECK(worlds[0] == GatewayWorld{kN64, "legends.n64.gateway.label", false});
    CHECK(worlds[1] == GatewayWorld{kDreamcast, "legends.dreamcast.gateway.label", false});
    // Asked of roots that are not there at all, it still answers.
    CHECK(usable(legendsGatewayWorlds(install / "missing", {}, install / "missing too")) ==
          std::vector<bool>{false, false});
    // Neither gateway leads anywhere, and no world past the two is offered.
    checkTowers(install, {false, false});
    CHECK_FALSE(towerOf(install, 2));
}

TEST_CASE("a Legends tower is usable once its campaign's extraction holds it whole",
          "[legends][gateways]") {
    const auto install = test::scratchDirectory("legends-gateways-installed");
    std::vector<bool> expected;
    SECTION("the N64 campaign alone, where the launcher installs it") {
        n64At(install / "n64/extracted");
        expected = {true, false};
    }
    SECTION("the Dreamcast campaign alone") {
        dreamcastAt(install / "dreamcast/extracted");
        expected = {false, true};
    }
    SECTION("both, under a development checkout's assets") {
        n64At(install / "assets/n64/extracted");
        dreamcastAt(install / "assets/dreamcast/extracted");
        const auto worlds = legendsGatewayWorlds(install / "assets/GUNE5D/Gauntlet",
                                                 install / "build/bin", install / "working");
        CHECK(usable(worlds) == std::vector<bool>{true, true});
        expected = {true, true};
    }
    SECTION("both, the towers' folders named in capitals") {
        fixture(install / "n64/extracted/LEVELS/TOWER2/WORLDS.WAD");
        fixture(install / "n64/extracted/LEVELS/TOWER2/OBJECTS.WAD");
        fixture(install / "n64/extracted/_PROGRAM/GAME.BIN");
        fixture(install / "n64/extracted/_PROGRAM/TOWER.BIN");
        fixture(install / "dreamcast/extracted/NATIVE/LEVELS/LEVELT1/WORLDS.ROM");
        fixture(install / "dreamcast/extracted/NATIVE/LEVELS/LEVELT1/OBJECTS.ROM");
        fixture(install / "dreamcast/extracted/NATIVE/LEVELS/LEVELT1/TEXTURES.ROM");
        expected = {true, true};
    }
    const auto worlds = worldsOf(install);
    CHECK(usable(worlds) == expected);
    checkTowers(install, expected);
    // The worlds and their names stay the campaigns' own, whatever is installed.
    REQUIRE(worlds.size() == 2);
    CHECK(worlds[0].id == kN64);
    CHECK(worlds[0].label == "legends.n64.gateway.label");
    CHECK(worlds[1].id == kDreamcast);
    CHECK(worlds[1].label == "legends.dreamcast.gateway.label");
}

TEST_CASE("a Legends tower missing what opening it needs is not usable, and hides no other",
          "[legends][gateways]") {
    const auto install = test::scratchDirectory("legends-gateways-broken");
    std::vector<bool> expected;
    SECTION("an N64 extraction without its stage table") {
        n64At(install / "n64/extracted", {.program = false});
        dreamcastAt(install / "dreamcast/extracted");
        expected = {false, true};
    }
    SECTION("an N64 extraction without its tower's own code") {
        n64At(install / "n64/extracted", {.tables = false});
        dreamcastAt(install / "dreamcast/extracted");
        expected = {false, true};
    }
    SECTION("an N64 extraction whose tables are empty") {
        n64At(install / "n64/extracted", {.program = false, .tables = false});
        fixture(install / "n64/extracted/_program/game.bin", "");
        fixture(install / "n64/extracted/_program/Tower.bin", "");
        dreamcastAt(install / "dreamcast/extracted");
        expected = {false, true};
    }
    SECTION("an N64 extraction with maps but not its tower") {
        fixture(install / "n64/extracted/levels/mount1/worlds.wad");
        fixture(install / "n64/extracted/levels/mount1/objects.wad");
        fixture(install / "n64/extracted/_program/game.bin");
        fixture(install / "n64/extracted/_program/Tower.bin");
        dreamcastAt(install / "dreamcast/extracted");
        expected = {false, true};
    }
    SECTION("a Dreamcast tower without its textures") {
        n64At(install / "n64/extracted");
        dreamcastAt(install / "dreamcast/extracted", false);
        expected = {true, false};
    }
    SECTION("campaigns the launcher has switched off") {
        n64At(install / "n64/extracted.off");
        dreamcastAt(install / "dreamcast/extracted.off");
        expected = {false, false};
    }
    CHECK(usable(worldsOf(install)) == expected);
    checkTowers(install, expected);
}

TEST_CASE("online gateways require the stage libraries, not just the tower",
          "[netplay][legends][gateways]") {
    const auto install = test::scratchDirectory("legends-gateways-netplay");
    const auto n64 = install / "n64/extracted";
    const auto dreamcast = install / "dreamcast/extracted/native";
    const auto online = [&] {
        return legendsGatewayWorlds(install / "Gauntlet", install / "bin", install / "working",
                                    true);
    };
    n64At(n64);
    dreamcastAt(dreamcast.parent_path());
    CHECK(ExpansionStages::mask(worldsOf(install)) == 3);
    CHECK(ExpansionStages::mask(online()) == 0);
    for (const auto name : ExpansionStages::maps(LegendsPlatform::N64)) {
        for (const auto* const file : {"worlds.wad", "objects.wad", "ipr.rom", "ist.rom"}) {
            fixture(n64 / "levels" / name / file);
        }
    }
    fixture(n64 / "_program/Boss.bin");
    for (const auto* const table : {"ppow", "pdec", "pgen", "ptrap", "ptel", "pcon", "prnd"}) {
        fixture(n64 / "items/generic" / (std::string{table} + ".rom"));
    }
    constexpr std::array kN64Dialogue{"audio/mort.mdir",           "strlib.wad",
                                      "english/advisor.wad",       "english/permadvice.wad",
                                      "english/scroll_mtn.wad",    "english/scroll_town.wad",
                                      "english/scroll_castle.wad", "english/scroll_battle.wad",
                                      "english/scroll_ice.wad",    "Font/glfm3.fnt",
                                      "Font/bigfont.fnt",          "hud/objects.wad"};
    CHECK(ExpansionStages::mask(online()) == 0);
    for (const auto* const file : kN64Dialogue) {
        fixture(n64 / file);
    }
    CHECK(ExpansionStages::mask(online()) == 1);
    for (const auto name : ExpansionStages::maps(LegendsPlatform::Dreamcast)) {
        for (const auto* const file : {"worlds.rom", "objects.rom", "anim.rom", "textures.rom"}) {
            fixture(dreamcast / "levels" / name / file);
        }
        fixture(dreamcast / formats::dreamcastLegendsWorldDataFile(name));
        fixture(dreamcast / "items" / name.substr(0, name.size() - 1) / "objects.rom");
    }
    for (const auto* const archive : {"generators", "powerups", "weapons"}) {
        fixture(dreamcast / archive / "objects.rom");
    }
    constexpr std::array kDreamcastDialogue{
        "disc/AUDIO/AUD_DATA.ROM", "disc/AUDIO/ANNOUNCE.BNK",   "native/fonts/8hi_fonts5.fnt",
        "native/fonts/font32.fnt", "native/static/objects.rom", "native/static/textures.rom"};
    CHECK(ExpansionStages::mask(online()) == 1);
    for (const auto* const file : kDreamcastDialogue) {
        fixture(dreamcast.parent_path() / file);
    }
    const auto complete = online();
    CHECK(ExpansionStages::mask(complete) == 3);
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(complete.size() == 2);
    CHECK(strings.get(complete[0].label) == "Legends N64");
    CHECK(strings.get(complete[1].label) == "Legends Dreamcast");
    for (const auto* const file : kN64Dialogue) {
        CAPTURE(file);
        fixture(n64 / file, "");
        CHECK(ExpansionStages::mask(online()) == 2);
        CHECK(ExpansionStages::mask(worldsOf(install)) == 3);
        fixture(n64 / file);
    }
    for (const auto* const file : kDreamcastDialogue) {
        CAPTURE(file);
        fixture(dreamcast.parent_path() / file, "");
        CHECK(ExpansionStages::mask(online()) == 1);
        CHECK(ExpansionStages::mask(worldsOf(install)) == 3);
        fixture(dreamcast.parent_path() / file);
    }
    fixture(n64 / "levels/boss1/ipr.rom", "");
    CHECK(ExpansionStages::mask(online()) == 2);
    fixture(dreamcast / "levels/levelb6/textures.rom", "");
    CHECK(ExpansionStages::mask(online()) == 0);
    CHECK(ExpansionStages::mask(worldsOf(install)) == 3);
}

TEST_CASE("the Legends towers are named in the user's own words", "[legends][gateways]") {
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    const auto worlds = worldsOf(test::scratchDirectory("legends-gateways-names"));
    REQUIRE(worlds.size() == 2);
    REQUIRE(strings.has(worlds[0].label));
    REQUIRE(strings.has(worlds[1].label));
    CHECK(strings.get(worlds[0].label) == "Legend of What Once Was");
    CHECK(strings.get(worlds[1].label) == "Legend of What Could Have Been");
}
