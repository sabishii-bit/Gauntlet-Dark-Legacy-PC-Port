#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/StagePaletteBuilder.h"
#include "game/addons/play/StageScheduleBuilder.h"

using namespace gdl;
using game::AddonPlaySet;
using game::ListedStage;
using game::PlayableAddon;
using game::StageList;
using game::StageListEntry;
using game::StagePaletteBuilder;
using game::StagePaletteRow;
using game::StageScheduleBuilder;

namespace {

using SharedAddon = std::shared_ptr<const PlayableAddon>;
using Rows = std::vector<StagePaletteRow>;

constexpr std::string_view kStage = "base:G1";

ListedStage stagePlacing(std::string_view source, std::string_view level,
                         const std::vector<u8>& paletteEntries) {
    ListedStage stage{.source = std::string(source), .level = std::string(level), .entries = {}};
    for (const u8 paletteEntry : paletteEntries) {
        StageListEntry entry;
        entry.paletteEntry = paletteEntry;
        stage.entries.push_back(entry);
    }
    return stage;
}

SharedAddon addonWith(std::vector<StageList> lists) {
    PlayableAddon addon;
    addon.stageLists = std::move(lists);
    return std::make_shared<const PlayableAddon>(std::move(addon));
}

SharedAddon addonListing(std::vector<ListedStage> stages) {
    return addonWith({StageList{.providedEntry = 0, .stages = std::move(stages)}});
}

SharedAddon addonPlacing(const std::vector<u8>& paletteEntries) {
    return addonListing({stagePlacing("base", "G1", paletteEntries)});
}

Rows rowsOf(const std::vector<SharedAddon>& addons) {
    return StagePaletteBuilder::build(
        StageScheduleBuilder::build(AddonPlaySet{.addons = addons, .preset = {}}, kStage));
}

} // namespace

TEST_CASE("without add-ons, and where no list names the stage, a stage needs nothing",
          "[addons][play]") {
    CHECK(rowsOf({}).empty());
    CHECK(rowsOf({addonWith({}), addonPlacing({}),
                  addonListing({stagePlacing("base", "G2", {1}), stagePlacing("n64", "G1", {2})})})
              .empty());
}

TEST_CASE("a stage needs what its own lists place, each palette entry once and in the palette's "
          "order",
          "[addons][play]") {
    CHECK(rowsOf({addonListing(
              {stagePlacing("base", "G2", {3}), stagePlacing("base", "G1", {5, 2, 5, 0, 2}),
               stagePlacing("base", "G3", {1})})}) == Rows{{.addon = 0, .paletteEntry = 0},
                                                           {.addon = 0, .paletteEntry = 2},
                                                           {.addon = 0, .paletteEntry = 5}});
}

TEST_CASE("several lists of a package need their things together", "[addons][play]") {
    CHECK(rowsOf({addonWith(
              {StageList{.providedEntry = 0, .stages = {stagePlacing("base", "G1", {4, 1})}},
               StageList{.providedEntry = 1, .stages = {stagePlacing("base", "G2", {9})}},
               StageList{.providedEntry = 2, .stages = {stagePlacing("base", "G1", {1, 0})}}})}) ==
          Rows{{.addon = 0, .paletteEntry = 0},
               {.addon = 0, .paletteEntry = 1},
               {.addon = 0, .paletteEntry = 4}});
}

TEST_CASE("the add-ons follow in the set's order, and each needs its things for itself",
          "[addons][play]") {
    CHECK(rowsOf({addonPlacing({7, 1}), addonListing({stagePlacing("base", "G2", {1})}),
                  addonPlacing({1, 0})}) == Rows{{.addon = 0, .paletteEntry = 1},
                                                 {.addon = 0, .paletteEntry = 7},
                                                 {.addon = 2, .paletteEntry = 0},
                                                 {.addon = 2, .paletteEntry = 1}});
}

TEST_CASE("a stage needs nothing for an add-on that rests as its ninth or for an entry past 255",
          "[addons][play]") {
    std::vector<u8> greedy(257, 2);
    greedy.back() = 9;
    std::vector<SharedAddon> addons{addonPlacing(greedy)};
    Rows expected{{.addon = 0, .paletteEntry = 2}};
    for (usize index = 1; index < 8; ++index) {
        addons.push_back(addonPlacing({1}));
        expected.push_back({.addon = index, .paletteEntry = 1});
    }
    addons.push_back(addonPlacing({1, 3}));
    CHECK(rowsOf(addons) == expected);
}

TEST_CASE("a list that places its whole palette many times needs each entry of it once",
          "[addons][play]") {
    std::vector<u8> placed;
    Rows expected;
    for (usize turn = 0; turn < 4; ++turn) {
        for (usize entry = 0; entry < PackageLimits::kMostPaletteEntries; ++entry) {
            placed.push_back(static_cast<u8>(entry));
        }
    }
    for (usize entry = 0; entry < PackageLimits::kMostPaletteEntries; ++entry) {
        expected.push_back({.addon = 0, .paletteEntry = static_cast<u8>(entry)});
    }
    CHECK(rowsOf({addonPlacing(placed)}) == expected);
}
