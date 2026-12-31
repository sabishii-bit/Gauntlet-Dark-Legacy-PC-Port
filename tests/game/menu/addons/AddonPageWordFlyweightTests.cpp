#include <array>
#include <set>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageWordFlyweight.h"

using namespace gdl;
using gdl::game::AddonPageKind;
using gdl::game::AddonPageLine;
using gdl::game::AddonPageSaves;
using gdl::game::AddonPageWord;
using gdl::game::AddonPageWordFlyweight;
using gdl::game::AddonPageWordRow;

namespace {

constexpr std::string_view kPrefix = "addons.";
constexpr std::string_view kIdAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.";

constexpr std::array kExpected{
    AddonPageWordRow{AddonPageWord::Title, "addons.title", 16, 0},
    AddonPageWordRow{AddonPageWord::Pending, "addons.state.pending", 12, 0},
    AddonPageWordRow{AddonPageWord::Mounted, "addons.state.mounted", 12, 0},
    AddonPageWordRow{AddonPageWord::LeftOut, "addons.state.leftOut", 12, 0},
    AddonPageWordRow{AddonPageWord::Stopped, "addons.state.stopped", 12, 0},
    AddonPageWordRow{AddonPageWord::Contents, "addons.contents", 12, 1},
    AddonPageWordRow{AddonPageWord::StageListKind, "addons.kind.stageList", 16, 0},
    AddonPageWordRow{AddonPageWord::RoomPresetKind, "addons.kind.roomPreset", 16, 0},
    AddonPageWordRow{AddonPageWord::UsualSaves, "addons.saves.usual", 20, 0},
    AddonPageWordRow{AddonPageWord::NoneOn, "addons.none", 60, 0},
    AddonPageWordRow{AddonPageWord::Loading, "addons.loading", 60, 0},
    AddonPageWordRow{AddonPageWord::Waiting, "addons.waiting", 60, 0},
    AddonPageWordRow{AddonPageWord::Unavailable, "addons.unavailable", 34, 0},
    AddonPageWordRow{AddonPageWord::Back, "addons.back", 16, 0},
    AddonPageWordRow{AddonPageWord::NotLoadedCount, "addons.notLoaded", 20, 1},
};

struct GivenWord {
    const AddonPageWordRow* given = nullptr;
    AddonPageWord expected = AddonPageWord::Title;
};

std::vector<GivenWord> wordsOfTheValues() {
    using Words = AddonPageWordFlyweight;
    return {
        {.given = &Words::of(AddonRowState::Pending), .expected = AddonPageWord::Pending},
        {.given = &Words::of(AddonRowState::Mounted), .expected = AddonPageWord::Mounted},
        {.given = &Words::of(AddonRowState::LeftOut), .expected = AddonPageWord::LeftOut},
        {.given = &Words::of(AddonRowState::Stopped), .expected = AddonPageWord::Stopped},
        {.given = &Words::of(AddonPageKind::StageList), .expected = AddonPageWord::StageListKind},
        {.given = &Words::of(AddonPageKind::RoomPreset), .expected = AddonPageWord::RoomPresetKind},
        {.given = &Words::of(AddonPageSaves::AsUsual), .expected = AddonPageWord::UsualSaves},
        {.given = &Words::of(AddonPageLine::Loading), .expected = AddonPageWord::Loading},
        {.given = &Words::of(AddonPageLine::Waiting), .expected = AddonPageWord::Waiting},
        {.given = &Words::of(AddonPageLine::Unavailable), .expected = AddonPageWord::Unavailable},
        {.given = &Words::of(AddonPageLine::NoneOn), .expected = AddonPageWord::NoneOn},
    };
}

} // namespace

TEST_CASE("the page says fifteen things, each with one identifier and one greatest length",
          "[game][menu][addon-page]") {
    const auto rows = AddonPageWordFlyweight::rows();
    REQUIRE(rows.size() == kExpected.size());
    for (usize place = 0; place < kExpected.size(); ++place) {
        const AddonPageWordRow& expected = kExpected.at(place);
        const AddonPageWordRow& row = AddonPageWordFlyweight::row(expected.word);
        CAPTURE(place, expected.id);
        CHECK(static_cast<usize>(row.word) == place);
        CHECK(&row == &rows[place]);
        CHECK(row.id == expected.id);
        CHECK(row.longest == expected.longest);
        CHECK(row.placeholders == expected.placeholders);
    }
}

TEST_CASE("no two things that the page says share an identifier", "[game][menu][addon-page]") {
    std::set<std::string_view> ids;
    for (const AddonPageWordRow& row : AddonPageWordFlyweight::rows()) {
        CAPTURE(row.id);
        CHECK(row.id.starts_with(kPrefix));
        CHECK(row.id.find_first_not_of(kIdAlphabet) == std::string_view::npos);
        CHECK(ids.insert(row.id).second);
    }
    CHECK(ids.size() == kExpected.size());
}

TEST_CASE("no identifier of the page is made of what a package can bring",
          "[game][menu][addon-page]") {
    for (const AddonPageWordRow& row : AddonPageWordFlyweight::rows()) {
        CAPTURE(row.id);
        CHECK_FALSE(StoredAddonId::fromText(row.id).has_value());
        CHECK_FALSE(row.id.contains("stage-list"));
        CHECK_FALSE(row.id.contains("room-preset"));
    }
}

TEST_CASE("every value of the page has a word of its own", "[game][menu][addon-page]") {
    std::set<AddonPageWord> words;
    const std::vector<GivenWord> given = wordsOfTheValues();
    for (usize place = 0; place < given.size(); ++place) {
        const auto& [row, expected] = given.at(place);
        CAPTURE(place, row->id);
        CHECK(row == &AddonPageWordFlyweight::row(expected));
        CHECK(row->word == expected);
        CHECK(words.insert(row->word).second);
    }
    CHECK(words.size() == given.size());
}
