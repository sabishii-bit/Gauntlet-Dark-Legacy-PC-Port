#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "LogCapture.h"
#include "TestSupport.h"
#include "expansions/dreamcast/hud/LegendsDreamcastHudFixture.h"
#include "expansions/dreamcast/menu/LegendsDreamcastTitleBackdrop.h"
#include "expansions/n64/menu/LegendsN64TitleBackdrop.h"
#include "expansions/shared/app/LegendsHudStyles.h"
#include "expansions/shared/app/LegendsTitleBackdrops.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/config/GameConfig.h"
#include "game/menu/TitleBackdrop.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** What the N64 background cannot be drawn without, under n64/extracted. */
constexpr std::array<std::string_view, 4> kN64Files{
    "movies/title/objects.wad", "movies/title/seq.wad", "movies/title/justloop.wad",
    "_program/game.bin"};
/** What the Dreamcast background cannot be drawn without, under dreamcast/extracted/native. */
constexpr std::array<std::string_view, 2> kDreamcastFiles{"static/objects.rom",
                                                          "static/textures.rom"};

/** The static set's pictures the Dreamcast background draws, at the original's sizes. */
constexpr std::array<test::DreamcastPicture, 10> kDreamcastPictures{{
    {.name = "OPTION_BACK_00", .width = 256, .height = 32, .mark = 1},
    {.name = "OPTION_BACK_01", .width = 256, .height = 32, .mark = 2},
    {.name = "OPTION_BACK_02", .width = 256, .height = 256, .mark = 3},
    {.name = "OPTION_BACK_03", .width = 256, .height = 256, .mark = 4},
    {.name = "OPTION_BACK_04", .width = 256, .height = 64, .mark = 5},
    {.name = "OPTION_BACK_05", .width = 256, .height = 64, .mark = 6},
    {.name = "OPTION_BACK_06", .width = 256, .height = 32, .mark = 7},
    {.name = "OPTION_BACK_07", .width = 256, .height = 32, .mark = 8},
    {.name = "GAUNTLET_LOGO_00", .width = 256, .height = 64, .mark = 9},
    {.name = "GAUNTLET_LOGO_01", .width = 256, .height = 64, .mark = 10},
}};

/** A small native file at `path`, or an empty one, its folders made. */
void fixture(const std::filesystem::path& path, std::string_view bytes = "native fixture") {
    std::filesystem::create_directories(path.parent_path());
    writeTextFile(path, bytes);
}

/** An N64 extraction at `extracted`: a map, as legendsMaps counts one, and every file the
 * background needs, holding something but no movie. */
void n64At(const std::filesystem::path& extracted) {
    fixture(extracted / "levels/tower2/worlds.wad");
    fixture(extracted / "levels/tower2/objects.wad");
    for (const std::string_view name : kN64Files) {
        fixture(extracted / name);
    }
}

/** A Dreamcast extraction at `extracted`, its native files under native: a map, as legendsMaps
 * counts one, and every file the background needs, holding something but no pictures. */
void dreamcastAt(const std::filesystem::path& extracted) {
    const auto native = extracted / "native";
    fixture(native / "levels/levelt1/worlds.rom");
    fixture(native / "levels/levelt1/objects.rom");
    for (const std::string_view name : kDreamcastFiles) {
        fixture(native / name);
    }
}

/** A Dreamcast extraction at `extracted` whose static set holds the background's pictures. */
void drawableDreamcastAt(const std::filesystem::path& extracted) {
    dreamcastAt(extracted);
    const test::DreamcastBank bank = test::dreamcastTextureBank(kDreamcastPictures);
    writeFile(extracted / "native" / kDreamcastFiles[0], bank.objects);
    writeFile(extracted / "native" / kDreamcastFiles[1], bank.textures);
}

/** Where a game installed in `install` looks, its data in `install/Gauntlet`. */
LegendsHudRoots rootsOf(const std::filesystem::path& install) {
    return {.assetRoot = install / "Gauntlet",
            .executableDirectory = install / "bin",
            .workingDirectory = install / "working"};
}

/** The N64 background's offer as the settings are given it. */
TitleBackdropOffer n64Offer(bool usable) {
    return {.id = std::string(kLegendsN64HudStyle),
            .label = std::string(kLegendsN64HudLabel),
            .usable = usable};
}

/** The Dreamcast background's offer as the settings are given it. */
TitleBackdropOffer dreamcastOffer(bool usable) {
    return {.id = std::string(kLegendsDreamcastHudStyle),
            .label = std::string(kLegendsDreamcastHudLabel),
            .usable = usable};
}

/** What opening background `id` under `roots` gave, and the warnings it wrote. */
struct Opening {
    std::unique_ptr<TitleBackdrop> backdrop;
    std::vector<std::string> warnings;
};

Opening openingOf(std::string_view id, const LegendsHudRoots& roots,
                  test::FakeRenderDevice& device) {
    Opening opening;
    opening.warnings = test::warningsWhile(
        [&] { opening.backdrop = openLegendsTitleBackdrop(id, device, roots); });
    return opening;
}

} // namespace

TEST_CASE("a GameCube-only installation can draw no Legends main menu background",
          "[legends][legends-title-backdrops]") {
    const auto install = test::scratchDirectory("legends-title-none");
    std::filesystem::create_directories(install / "Gauntlet");
    // Every Legends background is offered, in the settings' order, and none can be drawn.
    CHECK(legendsTitleBackdrops(rootsOf(install)) ==
          std::vector<TitleBackdropOffer>{n64Offer(false), dreamcastOffer(false)});

    // Asked of roots that are not there at all, it still answers.
    const LegendsHudRoots nowhere{.assetRoot = install / "missing",
                                  .executableDirectory = {},
                                  .workingDirectory = install / "missing too"};
    CHECK(std::ranges::none_of(legendsTitleBackdrops(nowhere), &TitleBackdropOffer::usable));

    // The backgrounds' files alone, without their campaigns' maps, are no installation.
    for (const std::string_view name : kN64Files) {
        fixture(install / "n64/extracted" / name);
    }
    for (const std::string_view name : kDreamcastFiles) {
        fixture(install / "dreamcast/extracted/native" / name);
    }
    CHECK(
        std::ranges::none_of(legendsTitleBackdrops(rootsOf(install)), &TitleBackdropOffer::usable));
}

TEST_CASE("the Dreamcast main menu background is usable only with each of its files holding "
          "something",
          "[legends][legends-title-backdrops]") {
    // It needs the static set alone, not the HUD look's fonts.
    CHECK(std::ranges::equal(legendsTitleBackdropRequiredFiles(kLegendsDreamcastHudStyle),
                             LegendsDreamcastTitleBackdrop::kRequiredFiles));
    CHECK(std::ranges::equal(LegendsDreamcastTitleBackdrop::kRequiredFiles, kDreamcastFiles));
    CHECK(legendsTitleBackdropRequiredFiles(kDarkLegacyTitleBackdrop).empty());
    CHECK(legendsTitleBackdropRequiredFiles("future").empty());

    const auto install = test::scratchDirectory("legends-title-files");
    dreamcastAt(install / "dreamcast/extracted");
    const LegendsHudRoots roots = rootsOf(install);
    REQUIRE(legendsTitleBackdrops(roots) ==
            std::vector<TitleBackdropOffer>{n64Offer(false), dreamcastOffer(true)});

    SECTION("a file gone") {
        const auto* removed = GENERATE("static/objects.rom", "static/textures.rom");
        CAPTURE(removed);
        REQUIRE(std::filesystem::remove(install / "dreamcast/extracted/native" / removed));
    }
    SECTION("a file cut short") {
        const auto* emptied = GENERATE("static/objects.rom", "static/textures.rom");
        CAPTURE(emptied);
        fixture(install / "dreamcast/extracted/native" / emptied, "");
    }
    SECTION("the extraction switched off") {
        std::filesystem::rename(install / "dreamcast/extracted",
                                install / "dreamcast/extracted.off");
    }
    CHECK(legendsTitleBackdrops(roots) ==
          std::vector<TitleBackdropOffer>{n64Offer(false), dreamcastOffer(false)});
}

TEST_CASE("the N64 main menu background is usable only with each of its files holding something",
          "[legends][legends-title-backdrops]") {
    // It needs the title movie and game.bin, not the HUD look's banks and fonts.
    CHECK(std::ranges::equal(legendsTitleBackdropRequiredFiles(kLegendsN64HudStyle),
                             LegendsN64TitleBackdrop::kRequiredFiles));
    CHECK(std::ranges::equal(LegendsN64TitleBackdrop::kRequiredFiles, kN64Files));

    const auto install = test::scratchDirectory("legends-title-n64-files");
    n64At(install / "n64/extracted");
    const LegendsHudRoots roots = rootsOf(install);
    REQUIRE(legendsTitleBackdrops(roots) ==
            std::vector<TitleBackdropOffer>{n64Offer(true), dreamcastOffer(false)});

    SECTION("a file gone") {
        const auto* removed = GENERATE("movies/title/objects.wad", "movies/title/seq.wad",
                                       "movies/title/justloop.wad", "_program/game.bin");
        CAPTURE(removed);
        REQUIRE(std::filesystem::remove(install / "n64/extracted" / removed));
    }
    SECTION("a file cut short") {
        const auto* emptied = GENERATE("movies/title/objects.wad", "movies/title/seq.wad",
                                       "movies/title/justloop.wad", "_program/game.bin");
        CAPTURE(emptied);
        fixture(install / "n64/extracted" / emptied, "");
    }
    SECTION("the extraction switched off") {
        std::filesystem::rename(install / "n64/extracted", install / "n64/extracted.off");
    }
    CHECK(legendsTitleBackdrops(roots) ==
          std::vector<TitleBackdropOffer>{n64Offer(false), dreamcastOffer(false)});
}

TEST_CASE("one Legends main menu background's fault hides no other",
          "[legends][legends-title-backdrops]") {
    const auto install = test::scratchDirectory("legends-title-fault");
    n64At(install / "n64/extracted");
    drawableDreamcastAt(install / "dreamcast/extracted");
    const LegendsHudRoots roots = rootsOf(install);
    REQUIRE(legendsTitleBackdrops(roots) ==
            std::vector<TitleBackdropOffer>{n64Offer(true), dreamcastOffer(true)});

    // The N64's movie cut short leaves the Dreamcast's offered, and the other way about.
    fixture(install / "n64/extracted/movies/title/justloop.wad", "");
    CHECK(legendsTitleBackdrops(roots) ==
          std::vector<TitleBackdropOffer>{n64Offer(false), dreamcastOffer(true)});
    fixture(install / "n64/extracted/movies/title/justloop.wad");
    REQUIRE(std::filesystem::remove(install / "dreamcast/extracted/native/static/textures.rom"));
    CHECK(legendsTitleBackdrops(roots) ==
          std::vector<TitleBackdropOffer>{n64Offer(true), dreamcastOffer(false)});
    drawableDreamcastAt(install / "dreamcast/extracted");

    // The N64's movie unreadable: it says so once, and the Dreamcast's still opens.
    test::FakeRenderDevice device;
    const Opening n64 = openingOf(kLegendsN64HudStyle, roots, device);
    CHECK(n64.backdrop == nullptr);
    REQUIRE(n64.warnings.size() == 1);
    CHECK(n64.warnings[0].starts_with("Title screen: the n64 background could not be opened "
                                      "(movies/title/justloop.wad: "));
    CHECK(device.texturesCreated == 0);
    const Opening dreamcast = openingOf(kLegendsDreamcastHudStyle, roots, device);
    REQUIRE(dreamcast.backdrop != nullptr);
    CHECK(dreamcast.warnings.empty());
}

TEST_CASE("a Legends main menu background that cannot be opened says why once and uploads nothing",
          "[legends][legends-title-backdrops]") {
    const auto install = test::scratchDirectory("legends-title-unopened");
    test::FakeRenderDevice device;

    // Dark Legacy's own and an id no Legends background has.
    for (const std::string_view id :
         std::array<std::string_view, 2>{kDarkLegacyTitleBackdrop, "future"}) {
        CAPTURE(id);
        const Opening opening = openingOf(id, rootsOf(install), device);
        CHECK(opening.backdrop == nullptr);
        REQUIRE(opening.warnings.size() == 1);
        CHECK(opening.warnings[0].find("no Legends background has that id") != std::string::npos);
    }

    // No extraction of its campaign.
    const Opening absent = openingOf(kLegendsDreamcastHudStyle, rootsOf(install), device);
    CHECK(absent.backdrop == nullptr);
    REQUIRE(absent.warnings.size() == 1);
    CHECK(absent.warnings[0] == "Title screen: the dreamcast background could not be opened (no "
                                "extraction of its campaign was found); drawing Dark Legacy's");

    // Its files there, holding no pictures.
    dreamcastAt(install / "dreamcast/extracted");
    REQUIRE(legendsTitleBackdrops(rootsOf(install)).back().usable);
    const Opening unreadable = openingOf(kLegendsDreamcastHudStyle, rootsOf(install), device);
    CHECK(unreadable.backdrop == nullptr);
    REQUIRE(unreadable.warnings.size() == 1);
    CHECK(unreadable.warnings[0].starts_with(
        "Title screen: the dreamcast background could not be opened (static/objects.rom with "));

    // A file gone between the settings' look and the title's opening.
    REQUIRE(std::filesystem::remove(install / "dreamcast/extracted/native/static/textures.rom"));
    const Opening gone = openingOf(kLegendsDreamcastHudStyle, rootsOf(install), device);
    CHECK(gone.backdrop == nullptr);
    REQUIRE(gone.warnings.size() == 1);
    CHECK(gone.warnings[0].find("static/textures.rom is missing or empty") != std::string::npos);
    CHECK(device.texturesCreated == 0);
}

TEST_CASE("the Dreamcast main menu background opens from its campaign's extraction",
          "[legends][legends-title-backdrops]") {
    const auto install = test::scratchDirectory("legends-title-opened");
    drawableDreamcastAt(install / "dreamcast/extracted");
    test::FakeRenderDevice device;
    const Opening opening = openingOf(kLegendsDreamcastHudStyle, rootsOf(install), device);
    REQUIRE(opening.backdrop != nullptr);
    CHECK(opening.warnings.empty());
    CHECK(opening.backdrop->id() == kLegendsDreamcastHudStyle);
    CHECK(device.texturesCreated == 3); // the joined picture and the logo's halves
}

TEST_CASE("the player's Dreamcast extraction offers and opens its main menu background",
          "[legends][legends-title-backdrops][assets]") {
    const auto checkout = test::dataDirectory().parent_path();
    if (!std::filesystem::is_regular_file(checkout /
                                          "assets/dreamcast/extracted/native/static/objects.rom")) {
        SKIP("Dreamcast extraction is not installed");
    }
    // As the game asks: from its data, the working folder the checkout.
    const LegendsHudRoots roots{.assetRoot = checkout / "assets/GUNE5D/Gauntlet",
                                .executableDirectory = {},
                                .workingDirectory = checkout};
    const auto offers = legendsTitleBackdrops(roots);
    const auto dreamcast =
        std::ranges::find(offers, kLegendsDreamcastHudStyle, &TitleBackdropOffer::id);
    REQUIRE(dreamcast != offers.end());
    CHECK(dreamcast->label == kLegendsDreamcastHudLabel);
    CHECK(dreamcast->usable);

    test::FakeRenderDevice device;
    const Opening opening = openingOf(kLegendsDreamcastHudStyle, roots, device);
    REQUIRE(opening.backdrop != nullptr);
    CHECK(opening.warnings.empty());
    CHECK(device.texturesCreated == 3);
}

TEST_CASE("the player's N64 extraction offers and opens its main menu background",
          "[legends][legends-title-backdrops][assets]") {
    const auto checkout = test::dataDirectory().parent_path();
    if (!std::ranges::all_of(kN64Files, [&](std::string_view name) {
            return std::filesystem::is_regular_file(checkout / "assets/n64/extracted" / name);
        })) {
        SKIP("N64 extraction is not installed");
    }
    // As the game asks: from its data, the working folder the checkout.
    const LegendsHudRoots roots{.assetRoot = checkout / "assets/GUNE5D/Gauntlet",
                                .executableDirectory = {},
                                .workingDirectory = checkout};
    const auto offers = legendsTitleBackdrops(roots);
    REQUIRE(offers.size() == 2);
    CHECK(offers[0] == n64Offer(true));

    test::FakeRenderDevice device;
    const Opening opening = openingOf(kLegendsN64HudStyle, roots, device);
    REQUIRE(opening.backdrop != nullptr);
    CHECK(opening.warnings.empty());
    CHECK(opening.backdrop->id() == kLegendsN64HudStyle);
    CHECK(device.texturesCreated > 0);
}
