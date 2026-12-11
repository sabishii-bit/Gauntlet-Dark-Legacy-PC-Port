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
#include "expansions/shared/app/LegendsHudStyles.h"
#include "expansions/shared/app/LegendsTitleBackdrops.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/config/GameConfig.h"
#include "game/menu/TitleBackdrop.h"

namespace {
using namespace gdl;
using namespace gdl::game;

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
          std::vector<TitleBackdropOffer>{dreamcastOffer(false)});

    // Asked of roots that are not there at all, it still answers.
    const LegendsHudRoots nowhere{.assetRoot = install / "missing",
                                  .executableDirectory = {},
                                  .workingDirectory = install / "missing too"};
    CHECK(std::ranges::none_of(legendsTitleBackdrops(nowhere), &TitleBackdropOffer::usable));

    // The background's files alone, without its campaign's maps, are no installation.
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
    REQUIRE(legendsTitleBackdrops(roots) == std::vector<TitleBackdropOffer>{dreamcastOffer(true)});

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
    CHECK(legendsTitleBackdrops(roots) == std::vector<TitleBackdropOffer>{dreamcastOffer(false)});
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
    REQUIRE(legendsTitleBackdrops(rootsOf(install)).front().usable);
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
