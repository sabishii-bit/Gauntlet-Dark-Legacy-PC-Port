#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageLayout.h"
#include "game/menu/addons/AddonPageWindowIterator.h"

using namespace gdl;
using Catch::Approx;
using gdl::game::AddonPageBar;
using gdl::game::AddonPageRow;
using gdl::game::AddonPageWindowIterator;

namespace {

using Rows = std::vector<AddonPageRow>;

struct EndCondition {
    usize rows = 0;
    usize lastFirst = 0;
    usize shown = 0;
};

constexpr usize kInView = 6;

AddonPageRow rowNamed(std::string addon) {
    return {.addon = std::move(addon), .kinds = {}};
}

Rows rowsNumbered(usize from, usize count) {
    Rows rows;
    for (usize number = from; number < from + count; ++number) {
        rows.push_back(rowNamed("addon-" + std::to_string(number)));
    }
    return rows;
}

AddonPageWindowIterator windowOver(const Rows& rows, usize inView = kInView) {
    AddonPageWindowIterator window;
    window.take(rows, inView);
    return window;
}

} // namespace

TEST_CASE("a window over the rows stops at both ends", "[game][menu][addon-page]") {
    const std::vector<EndCondition> conditions{
        {.rows = 0, .lastFirst = 0, .shown = 0},     {.rows = 1, .lastFirst = 0, .shown = 1},
        {.rows = 6, .lastFirst = 0, .shown = 6},     {.rows = 7, .lastFirst = 1, .shown = 6},
        {.rows = 256, .lastFirst = 250, .shown = 6}, {.rows = 257, .lastFirst = 251, .shown = 6},
        {.rows = 258, .lastFirst = 252, .shown = 6}};
    for (const EndCondition& condition : conditions) {
        CAPTURE(condition.rows);
        AddonPageWindowIterator window = windowOver(rowsNumbered(0, condition.rows));
        CHECK(window.first() == 0);
        CHECK(window.shown() == condition.shown);
        CHECK_FALSE(window.step(-1));
        CHECK_FALSE(window.step(-6));
        CHECK(window.first() == 0);

        usize steps = 0;
        while (steps < condition.rows && window.step(1)) {
            ++steps;
            CHECK(window.first() == steps);
            CHECK(window.shown() == condition.shown);
        }
        CHECK(steps == condition.lastFirst);
        CHECK_FALSE(window.step(1));
        CHECK_FALSE(window.step(6));
        CHECK(window.first() == condition.lastFirst);
    }
}

TEST_CASE("a step past an end stops at the end and says whether the window moved",
          "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(0, 16));
    CHECK(window.step(6));
    CHECK(window.first() == 6);
    CHECK_FALSE(window.step(0));
    CHECK(window.step(6));
    CHECK(window.first() == 10);
    CHECK_FALSE(window.step(6));
    CHECK(window.step(-6));
    CHECK(window.first() == 4);
    CHECK(window.step(-6));
    CHECK(window.first() == 0);

    CHECK(window.step(std::numeric_limits<s32>::max()));
    CHECK(window.first() == 10);
    CHECK_FALSE(window.step(std::numeric_limits<s32>::max()));
    CHECK(window.step(std::numeric_limits<s32>::min()));
    CHECK(window.first() == 0);
}

TEST_CASE("a new list keeps the first add-on in view first", "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(10, 20));
    REQUIRE(window.step(5));

    SECTION("when rows are added before it") {
        window.take(rowsNumbered(7, 23), kInView);
        CHECK(window.first() == 8);
    }
    SECTION("when rows before it are gone") {
        window.take(rowsNumbered(13, 17), kInView);
        CHECK(window.first() == 2);
    }
    SECTION("when the rows are the same") {
        window.take(rowsNumbered(10, 20), kInView);
        CHECK(window.first() == 5);
    }
    SECTION("when it is the only thing about the rows that stays") {
        Rows rows = rowsNumbered(40, 12);
        rows.at(3) = rowNamed("addon-15");
        window.take(rows, kInView);
        CHECK(window.first() == 3);
    }
    SECTION("and in view when it stands too near the end to be first") {
        window.take(rowsNumbered(7, 10), kInView);
        CHECK(window.first() == 4);
        CHECK(window.shown() == 6);
    }
}

TEST_CASE("a new list without the first add-on in view keeps the number inside the list",
          "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(10, 20));
    REQUIRE(window.step(5));

    SECTION("when that row alone is gone") {
        Rows rows = rowsNumbered(10, 20);
        rows.erase(rows.begin() + 5);
        window.take(rows, kInView);
        CHECK(window.first() == 5);
    }
    SECTION("when the list became shorter") {
        window.take(rowsNumbered(40, 8), kInView);
        CHECK(window.first() == 2);
        CHECK(window.shown() == 6);
    }
    SECTION("when all rows fit") {
        window.take(rowsNumbered(40, 3), kInView);
        CHECK(window.first() == 0);
        CHECK(window.shown() == 3);
    }
    SECTION("when the list is empty, and when it grows again") {
        window.take({}, kInView);
        CHECK(window.first() == 0);
        CHECK(window.shown() == 0);
        CHECK_FALSE(window.bar().has_value());
        CHECK_FALSE(window.step(1));

        window.take(rowsNumbered(0, 7), kInView);
        CHECK(window.first() == 0);
        CHECK(window.shown() == 6);
    }
}

TEST_CASE("a window reads its rows once and needs them no longer", "[game][menu][addon-page]") {
    AddonPageWindowIterator window;
    {
        Rows rows = rowsNumbered(0, 9);
        window.take(rows, kInView);
        for (AddonPageRow& row : rows) {
            row.addon = "gone";
        }
    }
    REQUIRE(window.step(2));
    window.take(rowsNumbered(1, 9), kInView);
    CHECK(window.first() == 1);
}

TEST_CASE("another number of rows in view keeps the window inside the list",
          "[game][menu][addon-page]") {
    const Rows rows = rowsNumbered(0, 9);
    AddonPageWindowIterator window = windowOver(rows, 5);
    CHECK(window.shown() == 5);
    REQUIRE(window.step(9));
    CHECK(window.first() == 4);

    window.take(rows, 6);
    CHECK(window.first() == 3);
    CHECK(window.shown() == 6);
}

TEST_CASE("a window without room shows nothing and still takes every call",
          "[game][menu][addon-page]") {
    const Rows rows = rowsNumbered(0, 3);
    AddonPageWindowIterator window = windowOver(rows, 0);
    CHECK(window.shown() == 0);
    CHECK(window.step(9));
    CHECK(window.shown() == 0);
    window.take(rows, 0);
    CHECK(window.first() == 2);
    window.take(rowsNumbered(0, 1), 0);
    CHECK(window.first() == 0);
    CHECK_FALSE(window.bar().has_value());
}

TEST_CASE("a bar stands only beside a list that is longer than the window",
          "[game][menu][addon-page]") {
    CHECK_FALSE(AddonPageWindowIterator{}.bar().has_value());
    CHECK_FALSE(windowOver({}).bar().has_value());
    CHECK_FALSE(windowOver(rowsNumbered(0, 1)).bar().has_value());
    CHECK_FALSE(windowOver(rowsNumbered(0, 6)).bar().has_value());
    CHECK(windowOver(rowsNumbered(0, 6), 5).bar().has_value());
    CHECK(windowOver(rowsNumbered(0, 7)).bar().has_value());
}

TEST_CASE("the thumb is as long as the share in view and stands where the window stands",
          "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(0, 12));
    const std::optional<AddonPageBar> atTheTop = window.bar();
    REQUIRE(atTheTop.has_value());
    CHECK(atTheTop->track == Rect{474.5f, 105.0f, 3.0f, 184.0f});
    CHECK(atTheTop->click == Rect{471.0f, 95.0f, 10.0f, 204.0f});
    CHECK(atTheTop->thumb == Rect{474.5f, 105.0f, 3.0f, 92.0f});

    REQUIRE(window.step(3));
    const std::optional<AddonPageBar> inTheMiddle = window.bar();
    REQUIRE(inTheMiddle.has_value());
    CHECK(inTheMiddle->thumb == Rect{474.5f, 151.0f, 3.0f, 92.0f});

    REQUIRE(window.step(3));
    const std::optional<AddonPageBar> atTheEnd = window.bar();
    REQUIRE(atTheEnd.has_value());
    CHECK(atTheEnd->thumb == Rect{474.5f, 197.0f, 3.0f, 92.0f});
}

TEST_CASE("the thumb of a long list keeps a length that can be seen", "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(0, 257));
    REQUIRE(window.step(251));
    const std::optional<AddonPageBar> bar = window.bar();
    REQUIRE(bar.has_value());
    CHECK(bar->thumb.height == 8.0f);
    CHECK(bar->thumb.bottom() == Approx(289.0f));
}

TEST_CASE("the window follows a drag of the thumb to both ends", "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(0, 257));
    CHECK(window.dragTo(289.0f));
    CHECK(window.first() == 251);
    CHECK_FALSE(window.dragTo(384.0f));
    CHECK(window.first() == 251);
    CHECK(window.dragTo(105.0f));
    CHECK(window.first() == 0);
    CHECK_FALSE(window.dragTo(-50.0f));
    CHECK(window.first() == 0);

    CHECK(window.dragTo(std::numeric_limits<f32>::max()));
    CHECK(window.first() == 251);
    CHECK(window.dragTo(std::numeric_limits<f32>::lowest()));
    CHECK(window.first() == 0);
}

TEST_CASE("a drag puts the middle of the thumb under the pointer", "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(0, 12));
    CHECK(window.dragTo(197.0f));
    CHECK(window.first() == 3);
    CHECK_FALSE(window.dragTo(204.0f));
    CHECK(window.first() == 3);
    CHECK(window.dragTo(205.0f));
    CHECK(window.first() == 4);
    CHECK_FALSE(window.dragTo(212.0f));
    CHECK(window.first() == 4);
}

TEST_CASE("nothing is dragged where all rows fit", "[game][menu][addon-page]") {
    AddonPageWindowIterator window = windowOver(rowsNumbered(0, 6));
    CHECK_FALSE(window.dragTo(289.0f));
    CHECK(window.first() == 0);
    AddonPageWindowIterator empty;
    CHECK_FALSE(empty.dragTo(289.0f));
    CHECK_FALSE(empty.step(1));
    CHECK(empty.shown() == 0);
}
