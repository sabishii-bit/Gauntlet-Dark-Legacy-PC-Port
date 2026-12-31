#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/platform/Input.h"
#include "engine/ui/SystemTextFlyweight.h"

#include "LogCapture.h"
#include "MenuPresses.h"
#include "game/config/GameConfig.h"
#include "game/menu/AddonPageFacade.h"
#include "game/menu/AddonPageStage.h"
#include "game/menu/addons/AddonPageLayout.h"
#include "game/menu/addons/AddonPageLimits.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace {

using namespace gdl;
using namespace gdl::test::addon_page;
using gdl::game::AddonPageLayout;
using gdl::game::AddonPageLimits;
using gdl::game::MenuAction;
using gdl::game::MenuInput;
using gdl::game::rowAreas;
using gdl::game::rowsBelow;
using gdl::game::runLineArea;
using gdl::test::MenuPresses;
using Way = MenuPresses::Way;

constexpr Vec2 kOwnFrame{kFrameWidth, kFrameHeight};
constexpr Vec2 kOnTheButton{256, 314};
constexpr Vec2 kOnTheMarkAbove{AddonPageLayout::kBarX, AddonPageLayout::kRowsTop + 2};
constexpr Vec2 kOnTheMarkBelow{AddonPageLayout::kBarX, AddonPageLayout::kRowsBottom - 2};
constexpr f32 kMiddleOfTheTrack =
    AddonPageLayout::kBarTrackArea.y + AddonPageLayout::kBarTrackArea.height / 2.0f;
constexpr Vec2 kOnTheTrack{AddonPageLayout::kBarX, kMiddleOfTheTrack};
constexpr MenuInput kNothing{};

MenuInput pointedAt(Vec2 place, Vec2 window = kOwnFrame) {
    const Letterbox fit = fitFrame(kFrameWidth, kFrameHeight, window.x, window.y);
    const Vec2 pixel{
        fit.offsetX + fit.scale * place.x * kFrameWidth / AddonPageLayout::kCanvasWidth,
        fit.offsetY + fit.scale * place.y * kFrameHeight / AddonPageLayout::kCanvasHeight};
    return {.pointer = pixel / window, .pointerNormalized = true};
}

MenuInput heldAt(Vec2 place) {
    MenuInput input = pointedAt(place);
    input.pointerHeld = true;
    return input;
}

MenuInput pressedAt(Vec2 place, Vec2 window = kOwnFrame) {
    MenuInput input = pointedAt(place, window);
    input.pointerHeld = true;
    input.pointerPressed = true;
    return input;
}

MenuInput turnedBy(f32 notches) {
    return {.pointerScroll = notches};
}

MenuInput pressed(Way way) {
    switch (way) {
    case Way::Up: return {.up = true, .upHeld = true};
    case Way::Down: return {.down = true, .downHeld = true};
    case Way::Left: return {.left = true, .leftHeld = true};
    case Way::Right: break;
    }
    return {.right = true, .rightHeld = true};
}

MenuInput held(Way way) {
    MenuInput input = pressed(way);
    input.up = input.down = input.left = input.right = false;
    return input;
}

std::string firstInView(PageStage& stage) {
    return stage.wordsIn(rowAreas(rowsBelow(0), 0).id);
}

std::vector<s32> ticksOfTheSteps(PageStage& stage, const MenuInput& input, s32 ticks) {
    std::vector<s32> steps;
    for (s32 tick = 1; tick <= ticks; ++tick) {
        if (stage.update(input) == MenuAction::Moved) {
            steps.push_back(tick);
        }
    }
    return steps;
}

std::vector<Rect> marksOf(PageStage& stage) {
    std::vector<Rect> marks;
    for (const Shape& shape : stage.shapes()) {
        if (shape.isMark()) {
            marks.push_back(shape.area);
        }
    }
    return marks;
}

} // namespace

TEST_CASE("every way out closes the page", "[game][menu][addon-page]") {
    const std::array<MenuInput, 6> waysOut{
        MenuInput{.select = true}, MenuInput{.start = true},       MenuInput{.back = true},
        MenuInput{.escape = true}, MenuInput{.pointerBack = true}, pressedAt(kOnTheButton)};
    for (usize way = 0; way < waysOut.size(); ++way) {
        CAPTURE(way);
        PageStage stage;
        REQUIRE(stage.open(listOf(numberedRows(7))));
        REQUIRE_FALSE(stage.drawn().empty());
        CHECK(stage.update() == MenuAction::None);
        REQUIRE(stage.page.isOpen());
        CHECK(stage.update(waysOut.at(way)) == MenuAction::Back);
        CHECK_FALSE(stage.page.isOpen());
        CHECK(stage.device.idleWaits == 1);
        CHECK(stage.drawn().empty());
        CHECK(stage.update(waysOut.at(way)) == MenuAction::None);
    }
}

TEST_CASE("the keys and the buttons that choose or go back close the page",
          "[game][menu][addon-page]") {
    const game::GameConfig config;
    const auto closes = [&config](MenuPresses::Device device, std::initializer_list<Key> keys,
                                  std::initializer_list<PadButton> buttons) {
        PageStage stage;
        REQUIRE(stage.open(listOf(numberedRows(7))));
        MenuPresses presses(device);
        return stage.update(presses.pressBound(config, keys, buttons)) == MenuAction::Back &&
               !stage.page.isOpen();
    };
    for (const Key key : {Key::Enter, Key::Space, Key::Backspace, Key::Escape}) {
        CAPTURE(static_cast<s32>(key));
        CHECK(closes(MenuPresses::Device::Keyboard, {key}, {}));
    }
    for (const PadButton button : {PadButton::A, PadButton::Y, PadButton::Start}) {
        CAPTURE(static_cast<s32>(button));
        CHECK(closes(MenuPresses::Device::Dpad, {}, {button}));
    }
}

TEST_CASE("up and down move the page by one add-on, left and right by the add-ons in view",
          "[game][menu][addon-page]") {
    const game::GameConfig config;
    for (const auto device : {MenuPresses::Device::Keyboard, MenuPresses::Device::Letters,
                              MenuPresses::Device::Dpad, MenuPresses::Device::Stick}) {
        CAPTURE(static_cast<s32>(device));
        PageStage stage;
        REQUIRE(stage.open(listOf(numberedRows(14))));
        MenuPresses presses(device);
        const auto after = [&](Way way) {
            const MenuAction action = stage.update(presses.press(config, {way}));
            return std::pair{action, firstInView(stage)};
        };
        CHECK(after(Way::Up) == std::pair{MenuAction::None, std::string("addon-0")});
        CHECK(after(Way::Left) == std::pair{MenuAction::None, std::string("addon-0")});
        CHECK(after(Way::Down) == std::pair{MenuAction::Moved, std::string("addon-1")});
        CHECK(after(Way::Down) == std::pair{MenuAction::Moved, std::string("addon-2")});
        CHECK(after(Way::Up) == std::pair{MenuAction::Moved, std::string("addon-1")});
        CHECK(after(Way::Right) == std::pair{MenuAction::Moved, std::string("addon-7")});
        CHECK(after(Way::Right) == std::pair{MenuAction::Moved, std::string("addon-8")});
        CHECK(after(Way::Right) == std::pair{MenuAction::None, std::string("addon-8")});
        CHECK(after(Way::Left) == std::pair{MenuAction::Moved, std::string("addon-2")});
        CHECK(after(Way::Left) == std::pair{MenuAction::Moved, std::string("addon-0")});
    }
}

TEST_CASE("seven add-ons move by one, and a list that fits does not move",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7))));
    CHECK(stage.update(pressed(Way::Down)) == MenuAction::Moved);
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 5).id) == "addon-6");
    CHECK(stage.update(pressed(Way::Down)) == MenuAction::None);
    CHECK(firstInView(stage) == "addon-1");

    REQUIRE(stage.open(listOf(numberedRows(6))));
    for (const MenuInput& input :
         {pressed(Way::Down), pressed(Way::Right), turnedBy(-1), pressedAt(kOnTheMarkBelow)}) {
        CHECK(stage.update(input) == MenuAction::None);
        CHECK(firstInView(stage) == "addon-0");
    }
}

TEST_CASE("the marks of the bar show on which side add-ons are out of view",
          "[game][menu][addon-page]") {
    constexpr Rect kAbove{472, 98, 8, 4};
    constexpr Rect kBelow{472, 292, 8, 4};
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(8))));
    CHECK(marksOf(stage) == std::vector{kBelow});
    stage.update(pressed(Way::Down));
    CHECK(marksOf(stage) == std::vector{kAbove, kBelow});
    stage.update(pressed(Way::Down));
    CHECK(marksOf(stage) == std::vector{kAbove});
}

TEST_CASE("a held direction repeats on the ladder of the game's lists",
          "[game][menu][addon-page]") {
    const std::vector<s32> ladder{30, 50, 60, 66, 69, 72, 75, 78, 80, 82, 84, 86, 87, 88, 89, 90};
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(AddonPageLimits::kMostRows))));
    CHECK(stage.update(pressed(Way::Down)) == MenuAction::Moved);
    CHECK(ticksOfTheSteps(stage, held(Way::Down), 90) == ladder);
    CHECK(firstInView(stage) == "addon-17");

    CHECK(stage.update(pressed(Way::Up)) == MenuAction::Moved);
    CHECK(ticksOfTheSteps(stage, held(Way::Up), 60) == std::vector<s32>{30, 50, 60});
    CHECK(stage.update() == MenuAction::None);
    CHECK(ticksOfTheSteps(stage, held(Way::Up), 60).empty());

    CHECK(stage.update(pressed(Way::Up)) == MenuAction::Moved);
    CHECK(ticksOfTheSteps(stage, held(Way::Up), 30) == std::vector<s32>{30});
    CHECK(firstInView(stage) == "addon-11");
}

TEST_CASE("a new press starts the ladder at its first rung, whatever the last one had left",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(20))));
    CHECK(stage.update() == MenuAction::None);
    CHECK(stage.update(kNothing, 100) == MenuAction::None);
    for (const Way way : {Way::Down, Way::Down, Way::Up}) {
        CHECK(stage.update(pressed(way)) == MenuAction::Moved);
        CHECK(ticksOfTheSteps(stage, held(way), 45) == std::vector<s32>{30});
    }
    CHECK(firstInView(stage) == "addon-2");
}

TEST_CASE("a long step of time takes every rung of the ladder that it passed",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(AddonPageLimits::kMostRows))));
    CHECK(stage.update(pressed(Way::Down), 100) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-1");
    CHECK(stage.update(held(Way::Down), 29) == MenuAction::None);
    CHECK(stage.update(held(Way::Down), 37) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-5");
}

TEST_CASE("a direction that was held before the page opened moves nothing",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(9))));
    CHECK(ticksOfTheSteps(stage, held(Way::Down), 100).empty());
    CHECK(ticksOfTheSteps(stage, held(Way::Right), 100).empty());
    CHECK(firstInView(stage) == "addon-0");
}

TEST_CASE("two directions at once move nothing, and no window turns while one is held",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(20))));
    stage.update(pressed(Way::Down));
    MenuInput both = pressed(Way::Down);
    both.up = both.upHeld = true;
    CHECK(stage.update(both) == MenuAction::None);
    MenuInput sideways = held(Way::Down);
    sideways.right = true;
    CHECK(stage.update(sideways) == MenuAction::None);
    CHECK(firstInView(stage) == "addon-1");
    CHECK(stage.update(pressed(Way::Right)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-7");
}

TEST_CASE("the wheel moves the page by one add-on a notch and adds up the parts",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(20))));
    CHECK(stage.update(turnedBy(1)) == MenuAction::None);
    CHECK(stage.update(turnedBy(-1)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-1");
    CHECK(stage.update(turnedBy(-3)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-4");
    CHECK(stage.update(turnedBy(1)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-3");

    const auto quarters = [&stage](s32 count, f32 way) {
        s32 moves = 0;
        for (s32 turn = 0; turn < count; ++turn) {
            moves += stage.update(turnedBy(0.25f * way)) == MenuAction::Moved ? 1 : 0;
        }
        return moves;
    };
    CHECK(quarters(3, -1) == 0);
    CHECK(quarters(1, -1) == 1);
    CHECK(firstInView(stage) == "addon-4");
    CHECK(quarters(3, -1) == 0);
    CHECK(quarters(1, 1) == 0);
    CHECK(quarters(3, -1) == 0);
    CHECK(quarters(1, -1) == 1);
    CHECK(firstInView(stage) == "addon-5");
}

TEST_CASE("a press on a mark of the bar moves the page by one add-on", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(20))));
    REQUIRE_FALSE(stage.drawn().empty());
    CHECK(stage.update(pressedAt(kOnTheMarkAbove)) == MenuAction::None);
    CHECK(stage.update(pressedAt(kOnTheMarkBelow)) == MenuAction::Moved);
    CHECK(stage.update(pressedAt(kOnTheMarkBelow)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-2");
    CHECK(stage.update(heldAt(kOnTheTrack)) == MenuAction::None);
    CHECK(stage.update(pressedAt(kOnTheMarkAbove)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-1");
}

TEST_CASE("the bar follows a pointer that took it until the button is let go",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(20))));
    REQUIRE_FALSE(stage.drawn().empty());
    const Vec2 farBelow{100, 380};
    CHECK(stage.update(heldAt(kOnTheTrack)) == MenuAction::None);
    CHECK(stage.update(pressedAt({460, kMiddleOfTheTrack})) == MenuAction::None);
    CHECK(stage.update(heldAt(kOnTheTrack)) == MenuAction::None);

    CHECK(stage.update(pressedAt(kOnTheTrack)) == MenuAction::None);
    CHECK(firstInView(stage) == "addon-0");
    CHECK(stage.update(heldAt(kOnTheTrack)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-7");
    CHECK(stage.update(heldAt(farBelow)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-14");
    CHECK(stage.update(heldAt(farBelow)) == MenuAction::None);

    SECTION("a released button lets the bar go") {
        CHECK(stage.update(pointedAt(kOnTheTrack)) == MenuAction::None);
        CHECK(stage.update(heldAt(kOnTheTrack)) == MenuAction::None);
    }
    SECTION("a pointer that leaves the window lets the bar go") {
        CHECK(stage.update() == MenuAction::None);
        CHECK(stage.update(heldAt(kOnTheTrack)) == MenuAction::None);
    }
    SECTION("a list that came to fit lets the bar go") {
        stage.list = listOf(numberedRows(6));
        CHECK(stage.update(heldAt(kOnTheTrack)) == MenuAction::None);
        stage.list = listOf(numberedRows(20));
        CHECK(stage.update(heldAt(farBelow)) == MenuAction::None);
        CHECK(firstInView(stage) == "addon-0");
        return;
    }
    CHECK(firstInView(stage) == "addon-14");
}

TEST_CASE("while the bar is held no key and no wheel moves the page", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(20))));
    REQUIRE_FALSE(stage.drawn().empty());
    stage.update(pressed(Way::Down));
    stage.update(turnedBy(-0.75f));
    stage.update(pressedAt(kOnTheTrack));
    stage.update(heldAt(kOnTheTrack));
    REQUIRE(firstInView(stage) == "addon-7");

    MenuInput all = heldAt(kOnTheTrack);
    all.pointerScroll = -1;
    all.down = all.downHeld = all.right = true;
    CHECK(stage.update(all, 100) == MenuAction::None);
    CHECK(ticksOfTheSteps(stage, held(Way::Down), 100).empty());
    CHECK(stage.update(turnedBy(-0.25f)) == MenuAction::None);
    CHECK(firstInView(stage) == "addon-7");
}

TEST_CASE("the button is where it is drawn, whatever the shape of the window",
          "[game][menu][addon-page]") {
    constexpr Rect kArea = AddonPageLayout::kButtonArea;
    const std::array inside{Vec2{kArea.x + 1, kArea.y + 1},
                            Vec2{kArea.right() - 1, kArea.bottom() - 1}, kOnTheButton};
    const std::array outside{Vec2{kArea.x - 1, kArea.y + 1}, Vec2{kArea.right() + 1, kArea.y + 1},
                             Vec2{kArea.x + 1, kArea.y - 1}, Vec2{kArea.x + 1, kArea.bottom() + 1}};
    PageStage stage;
    for (const Vec2 window : {Vec2{1920, 1080}, Vec2{600, 900}, kOwnFrame}) {
        CAPTURE(window.x, window.y);
        const Mat4 projection =
            makeLetterboxProjection(kFrameWidth, kFrameHeight, window.x, window.y);
        for (const Vec2 place : outside) {
            CAPTURE(place.x, place.y);
            REQUIRE(stage.open(listOf(numberedRows(7))));
            stage.page.render(stage.device, projection, kFrameWidth, kFrameHeight);
            CHECK(stage.update(pressedAt(place, window)) == MenuAction::None);
            CHECK(stage.page.isOpen());
        }
        for (const Vec2 place : inside) {
            CAPTURE(place.x, place.y);
            REQUIRE(stage.open(listOf(numberedRows(7))));
            stage.page.render(stage.device, projection, kFrameWidth, kFrameHeight);
            CHECK(stage.update(pointedAt(place, window)) == MenuAction::None);
            CHECK(stage.update(pressedAt(place, window)) == MenuAction::Back);
        }
    }
}

TEST_CASE("a click before the page was drawn hits nothing", "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7))));
    CHECK(stage.update(pressedAt(kOnTheButton)) == MenuAction::None);
    REQUIRE_FALSE(stage.drawn().empty());
    REQUIRE(stage.open(listOf(numberedRows(7))));
    CHECK(stage.update(pressedAt(kOnTheButton)) == MenuAction::None);
    CHECK(stage.page.isOpen());
}

TEST_CASE("an add-on that stops while the page is open changes its row and leaves the window",
          "[game][menu][addon-page]") {
    PageStage stage;
    Rows rows = numberedRows(9);
    REQUIRE(stage.open(listOf(rows)));
    stage.update(pressed(Way::Down));
    stage.update(pressed(Way::Down));
    const std::weak_ptr<const MountedAddonList> replaced = stage.list;

    rows.at(3).state = AddonRowState::Stopped;
    rows.at(3).code = "package.changed";
    stage.list = listOf(rows);
    CHECK(stage.update() == MenuAction::None);
    CHECK(replaced.expired());
    CHECK(stage.list.use_count() == 1);
    CHECK(firstInView(stage) == "addon-2");
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 1).id) == "addon-3");
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 1).state) == "addons.state.stopped");
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 1).code) == "package.changed");
    CHECK(stage.wordsIn(AddonPageLayout::kFootArea) == "addons.notLoaded 1");
}

TEST_CASE("a list that changes keeps the add-on that stands first", "[game][menu][addon-page]") {
    PageStage stage;
    Rows rows = numberedRows(9);
    REQUIRE(stage.open(listOf(rows)));
    stage.update(pressed(Way::Down));
    stage.update(pressed(Way::Down));

    rows.erase(rows.begin());
    stage.list = listOf(rows);
    CHECK(stage.update() == MenuAction::None);
    CHECK(firstInView(stage) == "addon-2");
    stage.list = listOf(numberedRows(9));
    CHECK(stage.update(pressed(Way::Down)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-3");

    stage.list = listOf(numberedRows(7));
    CHECK(stage.update() == MenuAction::None);
    CHECK(firstInView(stage) == "addon-1");
}

TEST_CASE("a list that grows from none to seven shows them and can be scrolled",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf({})));
    CHECK(stage.wordsIn(runLineArea(0)) == "addons.none");
    stage.list = listOf(numberedRows(7));
    CHECK(stage.update() == MenuAction::None);
    CHECK(stage.wordsIn(runLineArea(0)).empty());
    CHECK(firstInView(stage) == "addon-0");
    CHECK(stage.wordsIn(rowAreas(rowsBelow(0), 5).id) == "addon-5");
    CHECK(stage.update(pressed(Way::Down)) == MenuAction::Moved);
    CHECK(firstInView(stage) == "addon-1");
}

TEST_CASE("the list is asked for once in each call, and one that stays the same makes nothing",
          "[game][menu][addon-page]") {
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7, AddonRowState::Stopped))));
    const usize made = stage.madeTexts.size();
    const usize words = stage.askedWords.size();
    REQUIRE(stage.askedLists == 1);
    for (usize call = 0; call < 60; ++call) {
        CHECK(stage.update() == MenuAction::None);
        CHECK(stage.askedLists == call + 2);
    }
    stage.list = listOf(numberedRows(7, AddonRowState::Stopped));
    CHECK(stage.update() == MenuAction::None);
    CHECK(stage.madeTexts.size() == made);
    CHECK(stage.askedWords.size() == words);
    CHECK(stage.device.texturesCreated == made);
    CHECK(stage.device.idleWaits == 0);

    CHECK(stage.update(pressed(Way::Down)) == MenuAction::Moved);
    CHECK(stage.askedLists == 63);
    CHECK(stage.madeTexts.size() == made + 1);
    CHECK(stage.madeTexts.back() == "addon-6");
    CHECK(stage.update({.back = true}) == MenuAction::Back);
    CHECK(stage.askedLists == 64);
    stage.update();
    CHECK(stage.askedLists == 64);
}

TEST_CASE("the greatest list is walked to its end with few pictures kept",
          "[game][menu][addon-page]") {
    PageStage stage;
    stage.list = listOf(numberedRows(AddonPageLimits::kMostRows));
    CountingDevice device;
    device.picturesLeft = 1000;
    const bool opened = stage.page.open(device, stage.links());
    REQUIRE(opened);
    usize mostKept = device.picturesKept();
    usize moves = 0;
    while (stage.page.update(device, pressed(Way::Down), 1).action == MenuAction::Moved) {
        ++moves;
        mostKept = std::max(mostKept, device.picturesKept());
        REQUIRE(moves < AddonPageLimits::kMostRows);
    }
    CHECK(moves == AddonPageLimits::kMostRows - 6);
    CHECK(mostKept <= SystemTextFlyweight::kMostKept);
    CHECK(device.idleWaits > 0);
    CHECK(device.idleWaits < 10);
    const std::set<std::string> made(stage.madeTexts.begin(), stage.madeTexts.end());
    for (const AddonRow& row : stage.list->rows) {
        CAPTURE(row.addon);
        CHECK(made.contains(row.addon));
    }
    stage.page.close(device);
    CHECK(device.picturesKept() == 0);
}

TEST_CASE("no input changes the list, in any state and with any line", "[game][menu][addon-page]") {
    const std::array<std::pair<std::optional<StoreMode>, bool>, 5> runs{
        std::pair{std::optional<StoreMode>{}, false},
        std::pair{std::optional{StoreMode::Waiting}, false},
        std::pair{std::optional{StoreMode::Unavailable}, true},
        std::pair{std::optional{StoreMode::Writer}, true},
        std::pair{std::optional{StoreMode::Empty}, true}};
    const std::array<MenuInput, 14> inputs{pressed(Way::Up),
                                           pressed(Way::Down),
                                           pressed(Way::Left),
                                           pressed(Way::Right),
                                           held(Way::Down),
                                           turnedBy(-1),
                                           turnedBy(1),
                                           pressedAt(kOnTheMarkBelow),
                                           pressedAt(kOnTheTrack),
                                           heldAt(kOnTheMarkBelow),
                                           pressedAt({100, 110}),
                                           MenuInput{.pointerBack = true},
                                           MenuInput{.select = true},
                                           pressedAt(kOnTheButton)};
    for (const auto& [mode, settled] : runs) {
        for (const usize rows : {usize{0}, usize{12}}) {
            MountedAddonList shown{.mode = mode, .settled = settled, .rows = numberedRows(rows)};
            for (usize row = 0; row < rows; ++row) {
                shown.rows.at(row).state = static_cast<AddonRowState>(row % 4);
            }
            const auto list = std::make_shared<const MountedAddonList>(shown);
            for (const MenuInput& input : inputs) {
                PageStage stage;
                REQUIRE(stage.open(list));
                REQUIRE_FALSE(stage.drawn().empty());
                stage.update(input);
                stage.update(input, 30);
                CHECK(*list == shown);
            }
        }
    }
}

TEST_CASE("the page does not read the devices behind an input", "[game][menu][addon-page]") {
    Input devices;
    devices.beginPoll();
    for (const Key key : {Key::Down, Key::Right, Key::Enter, Key::Escape}) {
        devices.setKey(key, true);
    }
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(14))));
    CHECK(stage.update({.devices = &devices}, 100) == MenuAction::None);
    CHECK(stage.page.isOpen());
    CHECK(firstInView(stage) == "addon-0");
}

TEST_CASE("a page that cannot go on while it is open closes and is told once",
          "[game][menu][addon-page]") {
    const auto closesWith = [](PageStage& stage, const MenuInput& input) {
        MenuAction action = MenuAction::None;
        const test::LoggedRun logged =
            test::logWhile([&stage, &input, &action] { action = stage.update(input); });
        CHECK(logged.failure == nullptr);
        CHECK(action == MenuAction::Back);
        CHECK_FALSE(stage.page.isOpen());
        CHECK(stage.drawn().empty());
        CHECK(stage.update(input) == MenuAction::None);
        REQUIRE(logged.warnings.size() == 1);
        return logged.warnings.front();
    };
    PageStage stage;
    REQUIRE(stage.open(listOf(numberedRows(7))));
    stage.failingText = stage.madeTexts.size() + 1;

    SECTION("a font that fails during a scroll") {
        CHECK(closesWith(stage, pressed(Way::Down)).contains("no font"));
        CHECK(stage.device.idleWaits == 1);
    }
    SECTION("a font that fails for another list") {
        stage.list = listOf({addonRow("night-watch")});
        CHECK(closesWith(stage, kNothing).contains("no font"));
    }
    SECTION("a list that cannot be had") {
        stage.failingText = 0;
        bool isLost = false;
        game::AddonPageLinks links = stage.links();
        links.addons = [&isLost, &stage] {
            if (isLost) {
                throw std::runtime_error("no list");
            }
            return stage.list;
        };
        const bool opened = stage.page.open(stage.device, std::move(links));
        REQUIRE(opened);
        isLost = true;
        CHECK(closesWith(stage, kNothing).contains("no list"));
    }
    stage.failingText = 0;
    CHECK(stage.open(listOf(numberedRows(7))));
}

TEST_CASE("a device that is lost during a scroll closes the page with one warning",
          "[game][menu][addon-page]") {
    PageStage stage;
    stage.list = listOf(numberedRows(7));
    CountingDevice device;
    const bool opened = stage.page.open(device, stage.links());
    REQUIRE(opened);
    device.picturesLeft = 0;
    device.isLost = true;
    MenuAction action = MenuAction::None;
    const test::LoggedRun logged = test::logWhile([&stage, &device, &action] {
        action = stage.page.update(device, pressed(Way::Down), 1).action;
    });
    CHECK(logged.failure == nullptr);
    CHECK(action == MenuAction::Back);
    REQUIRE(logged.warnings.size() == 1);
    CHECK(logged.warnings.front().contains("no memory"));
    CHECK_FALSE(stage.page.isOpen());
    CHECK(device.picturesKept() == 0);
}
