#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/menu/addons/AddonPageLayout.h"

using namespace gdl;
using gdl::game::AddonPageLayout;
using gdl::game::AddonPageRowAreas;
using gdl::game::AddonPageRowsPlace;
using gdl::game::rowAreas;
using gdl::game::rowsBelow;
using gdl::game::runLineArea;

namespace {

struct NamedArea {
    std::string name;
    Rect area;
};

struct RowsCondition {
    usize lines = 0;
    f32 top = 0.0f;
    usize inView = 0;
};

bool overlap(const Rect& one, const Rect& other) {
    return one.x < other.right() && other.x < one.right() && one.y < other.bottom() &&
           other.y < one.bottom();
}

bool lieInside(const Rect& inner, const Rect& outer) {
    return inner.x >= outer.x && inner.right() <= outer.right() && inner.y >= outer.y &&
           inner.bottom() <= outer.bottom();
}

std::vector<NamedArea> areasOfRow(const AddonPageRowsPlace& place, usize row) {
    const AddonPageRowAreas areas = rowAreas(place, row);
    const std::string of = " of row " + std::to_string(row);
    return {{.name = "id" + of, .area = areas.id},
            {.name = "state" + of, .area = areas.state},
            {.name = "kinds" + of, .area = areas.kinds},
            {.name = "saves" + of, .area = areas.saves},
            {.name = "code" + of, .area = areas.code}};
}

std::vector<NamedArea> areasOfPage(usize lines) {
    std::vector<NamedArea> areas{{.name = "title", .area = AddonPageLayout::kTitleArea},
                                 {.name = "button", .area = AddonPageLayout::kButtonArea},
                                 {.name = "foot", .area = AddonPageLayout::kFootArea},
                                 {.name = "bar", .area = AddonPageLayout::kBarClickArea}};
    for (usize line = 0; line < lines; ++line) {
        areas.push_back({.name = "line " + std::to_string(line), .area = runLineArea(line)});
    }
    const AddonPageRowsPlace place = rowsBelow(lines);
    for (usize row = 0; row < place.inView; ++row) {
        for (const NamedArea& area : areasOfRow(place, row)) {
            areas.push_back(area);
        }
    }
    return areas;
}

} // namespace

TEST_CASE("the parts of the page stand at their places", "[game][menu][addon-page]") {
    CHECK(AddonPageLayout::kCanvasWidth == 512.0f);
    CHECK(AddonPageLayout::kCanvasHeight == 384.0f);
    CHECK(AddonPageLayout::kPanelArea == Rect{28.0f, 30.0f, 456.0f, 324.0f});
    CHECK(AddonPageLayout::kTitleArea == Rect{44.0f, 42.0f, 424.0f, 23.0f});
    CHECK(runLineArea(0) == Rect{44.0f, 76.0f, 424.0f, 14.0f});
    CHECK(runLineArea(1) == Rect{44.0f, 92.0f, 424.0f, 14.0f});
    CHECK(AddonPageLayout::kButtonArea == Rect{44.0f, 302.0f, 424.0f, 24.0f});
    CHECK(AddonPageLayout::kFootArea == Rect{44.0f, 331.0f, 424.0f, 15.0f});
}

TEST_CASE("each value of a row has a box of its own on two lines", "[game][menu][addon-page]") {
    const AddonPageRowAreas first = rowAreas(rowsBelow(1), 0);
    CHECK(first.id == Rect{50.0f, 98.0f, 290.0f, 15.0f});
    CHECK(first.state == Rect{346.0f, 98.0f, 122.0f, 15.0f});
    CHECK(first.kinds == Rect{50.0f, 114.0f, 190.0f, 12.0f});
    CHECK(first.saves == Rect{246.0f, 114.0f, 94.0f, 12.0f});
    CHECK(first.code == Rect{346.0f, 114.0f, 122.0f, 12.0f});

    const AddonPageRowAreas third = rowAreas(rowsBelow(2), 2);
    CHECK(third.id == Rect{50.0f, 180.0f, 290.0f, 15.0f});
    CHECK(third.state == Rect{346.0f, 180.0f, 122.0f, 15.0f});
    CHECK(third.kinds == Rect{50.0f, 196.0f, 190.0f, 12.0f});
    CHECK(third.saves == Rect{246.0f, 196.0f, 94.0f, 12.0f});
    CHECK(third.code == Rect{346.0f, 196.0f, 122.0f, 12.0f});
}

TEST_CASE("each further line for the run moves the rows down and takes those that no longer fit",
          "[game][menu][addon-page]") {
    const std::vector<RowsCondition> conditions{
        {.lines = 0, .top = 98.0f, .inView = 6},    {.lines = 1, .top = 98.0f, .inView = 6},
        {.lines = 2, .top = 114.0f, .inView = 5},   {.lines = 3, .top = 130.0f, .inView = 5},
        {.lines = 4, .top = 146.0f, .inView = 4},   {.lines = 11, .top = 258.0f, .inView = 1},
        {.lines = 12, .top = 274.0f, .inView = 0},  {.lines = 14, .top = 306.0f, .inView = 0},
        {.lines = 101, .top = 1698.0f, .inView = 0}};
    for (const RowsCondition& condition : conditions) {
        CAPTURE(condition.lines);
        const AddonPageRowsPlace place = rowsBelow(condition.lines);
        CHECK(place.top == condition.top);
        CHECK(place.inView == condition.inView);
    }
}

TEST_CASE("the rows in view end above the button", "[game][menu][addon-page]") {
    for (usize lines = 0; lines <= 11; ++lines) {
        const AddonPageRowsPlace place = rowsBelow(lines);
        REQUIRE(place.inView > 0);
        const f32 end = rowAreas(place, place.inView).id.y;
        CAPTURE(lines, end);
        CHECK(end <= 296.0f);
        CHECK(end + 33.0f > 296.0f);
        CHECK(end < AddonPageLayout::kButtonArea.y);
    }
}

TEST_CASE("no two boxes of the page overlap and all lie in the panel", "[game][menu][addon-page]") {
    for (usize lines = 0; lines <= 4; ++lines) {
        const std::vector<NamedArea> areas = areasOfPage(lines);
        for (usize one = 0; one < areas.size(); ++one) {
            const NamedArea& area = areas.at(one);
            CAPTURE(lines, area.name);
            CHECK(area.area.width > 0.0f);
            CHECK(area.area.height > 0.0f);
            CHECK(lieInside(area.area, AddonPageLayout::kPanelArea));
            for (usize other = one + 1; other < areas.size(); ++other) {
                CAPTURE(areas.at(other).name);
                CHECK_FALSE(overlap(area.area, areas.at(other).area));
            }
        }
    }
}

TEST_CASE("the boxes of a row end before the next row starts", "[game][menu][addon-page]") {
    const AddonPageRowsPlace place = rowsBelow(1);
    for (usize row = 0; row < place.inView; ++row) {
        const f32 next = rowAreas(place, row + 1).id.y;
        for (const NamedArea& area : areasOfRow(place, row)) {
            CAPTURE(area.name, next);
            CHECK(area.area.bottom() <= next);
        }
    }
}

TEST_CASE("the panel lies in the space of the page", "[game][menu][addon-page]") {
    CHECK(lieInside(AddonPageLayout::kPanelArea,
                    {0.0f, 0.0f, AddonPageLayout::kCanvasWidth, AddonPageLayout::kCanvasHeight}));
}

TEST_CASE("the track of the bar leaves room for a mark at each end", "[game][menu][addon-page]") {
    CHECK(AddonPageLayout::kBarX == 476.0f);
    CHECK(AddonPageLayout::kBarMarkSize == 4.0f);
    CHECK(AddonPageLayout::kBarMarkGap == 3.0f);
    CHECK(AddonPageLayout::kBarTrackArea == Rect{474.5f, 105.0f, 3.0f, 184.0f});
    CHECK(AddonPageLayout::kBarClickArea == Rect{471.0f, 95.0f, 10.0f, 204.0f});
}
