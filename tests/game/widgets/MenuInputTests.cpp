
#include <array>
#include <cmath>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/platform/Input.h"

#include "game/config/GameConfig.h"
#include "game/widgets/MenuInput.h"

namespace {

using namespace gdl;
using gdl::game::MenuBindings;
using gdl::game::MenuInput;
using gdl::game::MenuInputSource;
using gdl::game::readMenuInput;

TEST_CASE("bound mouse clicks remain pointer actions instead of global menu commands",
          "[game][menu][mouse]") {
    gdl::game::GameConfig config;
    config.controls[0].customized = true;
    auto& bindings = config.controls[0].menu;
    bindings.select = {Key::MouseLeft, Key::Enter};
    bindings.start = {Key::MouseLeft};
    bindings.back = {Key::MouseRight};
    bindings.up = {Key::MouseLeft};
    bindings.down = {Key::MouseRight};
    Input input;
    input.setKey(Key::MouseLeft, true);
    input.setKey(Key::MouseRight, true);
    input.setPointer({0.6f, 0.2f, true, true});
    const auto menu = gdl::game::readSharedMenuInput(input, config);
    CHECK(menu.pointerPressed);
    CHECK(menu.pointerHeld);
    CHECK(menu.buttonPressed);
    CHECK_FALSE(menu.select);
    CHECK_FALSE(menu.start);
    CHECK_FALSE(menu.back);
    CHECK_FALSE(menu.up);
    CHECK_FALSE(menu.down);
    CHECK_FALSE(menu.upHeld);
    CHECK_FALSE(menu.downHeld);
    CHECK(gdl::game::readMovieMenuInput(input, config).start);
    // A simultaneous real keyboard/pad command still reaches its owner.
    input.setKey(Key::Enter, true);
    CHECK(gdl::game::readSharedMenuInput(input, config).select);
    CHECK(gdl::game::readPauseMenuInput(input, config, 0).select);
}

TEST_CASE("scroll continuation accepts fresh buttons on assigned devices without bindings",
          "[game][menu][scroll-input]") {
    const MenuBindings unbound{};
    for (usize i = 1; i < static_cast<usize>(Key::Count); ++i) {
        const auto key = static_cast<Key>(i);
        CAPTURE(i);
        Input input;
        input.setKey(key, true);
        CHECK(readMenuInput(input, unbound, {true, MenuInputSource::kNoPad}).buttonPressed);
        CHECK_FALSE(readMenuInput(input, unbound, {false, 3}).buttonPressed);
        input.beginPoll();
        CHECK_FALSE(readMenuInput(input, unbound).buttonPressed);
    }
    for (usize i = 0; i < static_cast<usize>(PadButton::Count); ++i) {
        CAPTURE(i);
        Input input;
        PadSnapshot pad;
        pad.connected = true;
        pad.buttons[i] = true;
        const auto button = static_cast<PadButton>(i);
        if (button == PadButton::LeftTrigger || button == PadButton::RightTrigger) {
            const auto axis =
                button == PadButton::LeftTrigger ? PadAxis::LeftTrigger : PadAxis::RightTrigger;
            pad.axes[static_cast<usize>(axis)] = 1;
        }
        input.setPad(3, pad);
        const bool stick = button >= PadButton::LeftStickUp && button <= PadButton::LeftStickLeft;
        CHECK(readMenuInput(input, unbound, {false, 3}).buttonPressed == !stick);
        CHECK_FALSE(readMenuInput(input, unbound, {true, 0}).buttonPressed);
        input.beginPoll();
        CHECK_FALSE(readMenuInput(input, unbound, {false, 3}).buttonPressed);
    }
    Input mouse;
    mouse.setPointer({0.5f, 0.5f, true, true});
    CHECK(readMenuInput(mouse, unbound, {true, MenuInputSource::kNoPad}).buttonPressed);
    CHECK_FALSE(readMenuInput(mouse, unbound, {false, 3}).buttonPressed);
    mouse.beginPoll();
    mouse.scrollPointer(1);
    CHECK_FALSE(readMenuInput(mouse, unbound).buttonPressed);
}

TEST_CASE("a mouse click skips movies without becoming a global menu confirmation",
          "[game][menu][movie][mouse]") {
    const gdl::game::GameConfig config;
    Input input;
    // The full client area accepts a movie click, including its letterbox margins.
    input.setPointer({0.01f, 0.5f, true, true});
    CHECK(gdl::game::readMovieMenuInput(input, config).start);
    for (s32 player = 0; player < 4; ++player) {
        CHECK(gdl::game::readMovieMenuInput(input, config, player).start);
    }
    const auto ordinary = gdl::game::readSharedMenuInput(input, config);
    CHECK(ordinary.pointerPressed);
    CHECK_FALSE(ordinary.start);
    CHECK_FALSE(ordinary.select);

    // Holding that click through the next movie or menu must not skip/confirm again.
    input.beginPoll();
    CHECK(gdl::game::readMovieMenuInput(input, config).pointerHeld);
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config).start);
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config, 2).start);
    input.setPointer({0.01f, 0.5f, true, false});
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config).start);
    input.beginPoll();
    input.setPointer({0.01f, 0.5f, true, true});
    CHECK(gdl::game::readMovieMenuInput(input, config).start);
}

TEST_CASE("online movie mouse votes belong only to the keyboard player",
          "[game][menu][movie-skip][mouse]") {
    const gdl::game::GameConfig config;
    Input input;
    input.setPointer({0.5f, 0.5f, true, true});
    CHECK(gdl::game::readOnlineMovieSkipInput(input, config, 0));
    for (s32 player = 1; player < 4; ++player) {
        CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, player));
        // Offline's shared movie click remains unchanged.
        CHECK(gdl::game::readMovieMenuInput(input, config, player).start);
    }
    input.beginPoll();
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 0));
    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::Start)] = true;
    input.setPad(2, pad);
    CHECK(gdl::game::readOnlineMovieSkipInput(input, config, 2));
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 0));
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 1));
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 3));
}

TEST_CASE("an online menu a controller player opened leaves the mouse and Escape to the keyboard",
          "[game][menu][online-pause]") {
    const gdl::game::GameConfig config;
    Input input;
    input.setPointer({0.5f, 0.5f, true, true});
    input.latchPointer();
    input.latchPointerBack();
    input.scrollPointer(1);
    input.setKey(Key::Escape, true);
    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::Y)] = true;
    input.setPad(1, pad);
    // The pause reading gives the mouse and Escape to whoever's menu it is.
    const auto offline = gdl::game::readPauseMenuInput(input, config, 1);
    CHECK(offline.pointer);
    CHECK(offline.pointerBack);
    CHECK(offline.escape);
    // Online the keyboard player plays on behind it: the controller player keeps their own Back.
    const auto controller = gdl::game::readOnlinePauseInput(input, config, 1, false);
    CHECK(controller.back);
    CHECK_FALSE(controller.pointer);
    CHECK_FALSE(controller.pointerNormalized);
    CHECK_FALSE(controller.pointerPressed);
    CHECK_FALSE(controller.pointerHeld);
    CHECK_FALSE(controller.pointerBack);
    CHECK(controller.pointerScroll == 0);
    CHECK_FALSE(controller.escape);
    // The keyboard player's own menu, or a controller player's with nobody on the keyboard,
    // keeps both.
    const auto keyboard = gdl::game::readOnlinePauseInput(input, config, 0, true);
    CHECK(keyboard.pointer);
    CHECK(keyboard.pointerPressed);
    CHECK(keyboard.pointerHeld);
    CHECK(keyboard.pointerBack);
    CHECK(keyboard.pointerScroll == 1);
    CHECK(keyboard.escape);
    CHECK_FALSE(keyboard.back); // the controller's Y is not the keyboard player's
    CHECK(gdl::game::readOnlinePauseInput(input, config, 1, true).escape);
}

TEST_CASE("the online recovery menu reads every local player, the mouse and Escape",
          "[game][menu][online-pause]") {
    const gdl::game::GameConfig config;
    Input input;
    input.setPointer({0.5f, 0.5f, true, true});
    input.setKey(Key::Escape, true);
    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::Start)] = true;
    input.setPad(2, pad);
    const auto recovery = gdl::game::readOnlinePauseInput(input, config, -1, true);
    CHECK(recovery.start);
    CHECK(recovery.escape);
    CHECK(recovery.pointer);
    CHECK(recovery.pointerHeld);
}

TEST_CASE("online movie votes follow a reassigned keyboard and remapped action",
          "[game][menu][movie-skip][input]") {
    gdl::game::GameConfig config;
    config.controls[0].device = "none";
    config.controls[2].device = "keyboard";
    config.controls[2].customized = true;
    config.controls[2].menu.start = {Key::F2};
    config.controls[2].menu.select = {Key::F3};
    Input input;
    input.setPointer({0.5f, 0.5f, true, true});
    CHECK(gdl::game::readOnlineMovieSkipInput(input, config, 2));
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 0));
    input.beginPoll();
    input.setKey(Key::Enter, true);
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 2));
    input.setKey(Key::F3, true);
    CHECK(gdl::game::readOnlineMovieSkipInput(input, config, 2));
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 0));
    input.beginPoll();
    CHECK_FALSE(gdl::game::readOnlineMovieSkipInput(input, config, 2));
    input.setKey(Key::F2, true);
    CHECK(gdl::game::readOnlineMovieSkipInput(input, config, 2));
}

TEST_CASE("movie skips retain short mouse taps but ignore motion scrolling and outside clicks",
          "[game][menu][movie][mouse]") {
    const gdl::game::GameConfig config;
    Input polled;
    Input simulation;
    polled.setPointer({0.5f, 0.5f, true, false});
    polled.latchPointer();
    simulation.accumulate(polled);
    polled.beginPoll();
    simulation.accumulate(polled);
    CHECK(gdl::game::readMovieMenuInput(simulation, config).start);
    simulation.beginPoll();
    CHECK_FALSE(gdl::game::readMovieMenuInput(simulation, config).start);

    polled.setPointer({0.75f, 0.75f, true, false});
    polled.scrollPointer(1);
    polled.latchPointerBack();
    CHECK_FALSE(gdl::game::readMovieMenuInput(polled, config).start);
    polled.setPointer({1.1f, 0.5f, false, true});
    polled.latchPointer();
    CHECK_FALSE(gdl::game::readMovieMenuInput(polled, config).start);
}

TEST_CASE("movie skipping preserves keyboard controller and per-player remapped bindings",
          "[game][menu][movie][input]") {
    gdl::game::GameConfig config;
    Input input;
    input.setKey(Key::Enter, true);
    CHECK(gdl::game::readMovieMenuInput(input, config).start);
    CHECK(gdl::game::readMovieMenuInput(input, config, 0).start);
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config, 2).start);
    input.beginPoll();
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config).start);

    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::Start)] = true;
    input.setPad(2, pad);
    CHECK(gdl::game::readMovieMenuInput(input, config).start);
    CHECK(gdl::game::readMovieMenuInput(input, config, 2).start);
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config, 0).start);
    input.beginPoll();
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config, 2).start);
    input.setKey(Key::Space, true);
    CHECK(gdl::game::readMovieMenuInput(input, config).select);
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config).start);

    auto& profile = config.controls[0];
    profile.customized = true;
    profile.menu.start = {Key::F};
    input.setKey(Key::Enter, false);
    input.beginPoll();
    input.setKey(Key::Enter, true);
    CHECK_FALSE(gdl::game::readMovieMenuInput(input, config, 0).start);
    input.setKey(Key::F, true);
    CHECK(gdl::game::readMovieMenuInput(input, config, 0).start);
    CHECK(gdl::game::readMovieMenuInput(input, config).start);
}

TEST_CASE("pointer regions isolate player lanes without taking away device commands",
          "[game][menu][mouse][multiplayer]") {
    for (const auto extent : std::array{Vec2{640, 448}, Vec2{1920, 1080}, Vec2{900, 1200}}) {
        const Mat4 transform = makeLetterboxProjection(512, 384, extent.x, extent.y);
        for (s32 owner = 0; owner < 4; ++owner) {
            const Vec4 point =
                transform * Vec4{static_cast<f32>(owner) * 128.0f + 64, 180, 0.5f, 1};
            Input raw;
            raw.setPointer({(point.x / point.w + 1) / 2, (point.y / point.w + 1) / 2, true, true});
            raw.latchPointerBack();
            raw.scrollPointer(-2.5f);
            for (s32 lane = 0; lane < 4; ++lane) {
                const auto input = readMenuInput(raw, {}, MenuInputSource::forPlayer(lane));
                const Rect region{static_cast<f32>(lane) * 128.0f, 0, 128, 384};
                const auto mapped = gdl::game::mapMenuPointer(input, transform, region);
                CHECK(mapped.pointer.has_value() == (lane == owner));
                CHECK(mapped.pointerPressed == (lane == owner));
                CHECK(mapped.pointerHeld == (lane == owner));
                CHECK(mapped.pointerBack == (lane == owner));
                CHECK(mapped.back == (lane == owner));
                CHECK(mapped.pointerScroll == (lane == owner ? -2.5f : 0));
                MenuInput device = input;
                device.back = true;
                device.down = true;
                const auto simultaneous = gdl::game::mapMenuPointer(device, transform, region);
                CHECK(simultaneous.back);
                CHECK(simultaneous.down);
            }
        }
    }
    MenuInput boundary;
    boundary.pointer = Vec2{128, 20};
    boundary.pointerPressed = true;
    CHECK_FALSE(gdl::game::mapMenuPointer(boundary, Mat4{1}, Rect{0, 0, 128, 384}).pointer);
    CHECK(gdl::game::mapMenuPointer(boundary, Mat4{1}, Rect{128, 0, 128, 384}).pointer);
    Input outside;
    outside.scrollPointer(1);
    CHECK(readMenuInput(outside, {}).pointerScroll == 0);
}

TEST_CASE("mouse taps survive render polls and map through letterboxed canvas coordinates",
          "[game][menu][mouse]") {
    Input polled;
    Input simulation;
    polled.beginPoll();
    polled.setPointer({0.5f, 0.5f, true, false});
    polled.latchPointer();
    polled.latchPointerBack();
    simulation.accumulate(polled);
    polled.beginPoll();
    simulation.accumulate(polled);
    const auto menu = readMenuInput(simulation, MenuBindings{}, MenuInputSource::forPlayer(2));
    REQUIRE(menu.pointer);
    CHECK(menu.pointerPressed);
    CHECK_FALSE(menu.pointerHeld);
    const auto transform = makeLetterboxProjection(512, 384, 1920, 1080);
    const auto mapped = gdl::game::mapMenuPointer(menu, transform);
    REQUIRE(mapped.pointer);
    CHECK(std::abs(mapped.pointer->x - 256) < 0.001f);
    CHECK(std::abs(mapped.pointer->y - 192) < 0.001f);
    CHECK(mapped.back);
    simulation.beginPoll();
    CHECK_FALSE(readMenuInput(simulation, MenuBindings{}).pointerPressed);
    polled.setPointer({0, 0.5f, true, false});
    const auto margin = gdl::game::mapMenuPointer(readMenuInput(polled, MenuBindings{}), transform);
    REQUIRE(margin.pointer);
    CHECK(margin.pointer->x < 0);
    polled.setPointer({0, 0, false, false});
    CHECK_FALSE(readMenuInput(polled, MenuBindings{}).pointer);
}

TEST_CASE("keyboard presses map to menu commands", "[game][menu]") {
    Input input;
    input.beginPoll();
    REQUIRE_FALSE(readMenuInput(input, MenuBindings{}).any());

    input.setKey(Key::Enter, true);
    MenuInput menu = readMenuInput(input, MenuBindings{});
    REQUIRE(menu.select);
    REQUIRE(menu.start);
    REQUIRE_FALSE(menu.back);

    input.beginPoll();
    input.setKey(Key::Down, true);
    input.setKey(Key::Backspace, true);
    menu = readMenuInput(input, MenuBindings{});
    REQUIRE(menu.down);
    REQUIRE(menu.back);
    REQUIRE_FALSE(menu.select);

    input.beginPoll();
    menu = readMenuInput(input, MenuBindings{});
    REQUIRE_FALSE(menu.any());
}

TEST_CASE("pad buttons map to menu commands", "[game][menu]") {
    Input input;
    input.beginPoll();
    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::DpadUp)] = true;
    pad.buttons[static_cast<usize>(PadButton::Y)] = true;
    input.setPad(2, pad);
    const MenuInput menu = readMenuInput(input, MenuBindings{});
    REQUIRE(menu.up);
    REQUIRE(menu.back);
    REQUIRE_FALSE(menu.start);

    input.beginPoll();
    pad.buttons[static_cast<usize>(PadButton::Start)] = true;
    input.setPad(2, pad);
    const MenuInput next = readMenuInput(input, MenuBindings{});
    REQUIRE(next.start);
    REQUIRE_FALSE(next.up);
}

TEST_CASE("bindings decide which keys and buttons count", "[game][menu]") {
    MenuBindings bindings;
    bindings.select = {Key::X};
    bindings.start = {};
    bindings.padSelect = {PadButton::Y};
    Input input;
    input.beginPoll();
    input.setKey(Key::Enter, true);
    REQUIRE_FALSE(readMenuInput(input, bindings).any());

    input.beginPoll();
    input.setKey(Key::X, true);
    REQUIRE(readMenuInput(input, bindings).select);

    input.beginPoll();
    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::Y)] = true;
    input.setPad(0, pad);
    REQUIRE(readMenuInput(input, bindings).select);
}

TEST_CASE("held directions are reported alongside presses", "[game][menu]") {
    Input input;
    input.beginPoll();
    input.setKey(Key::Up, true);
    MenuInput menu = readMenuInput(input, MenuBindings{});
    REQUIRE(menu.up);
    REQUIRE(menu.upHeld);
    input.beginPoll();
    menu = readMenuInput(input, MenuBindings{});
    REQUIRE_FALSE(menu.up);
    REQUIRE(menu.upHeld);
    REQUIRE_FALSE(menu.downHeld);
    input.beginPoll();
    input.setKey(Key::Up, false);
    PadSnapshot pad;
    pad.connected = true;
    pad.buttons[static_cast<usize>(PadButton::DpadLeft)] = true;
    input.setPad(1, pad);
    menu = readMenuInput(input, MenuBindings{}, MenuInputSource::forPlayer(1));
    REQUIRE(menu.left);
    REQUIRE(menu.leftHeld);
    REQUIRE_FALSE(menu.upHeld);
    REQUIRE_FALSE(readMenuInput(input, MenuBindings{}, MenuInputSource::forPlayer(0)).leftHeld);
}

TEST_CASE("four controllers steer only their own menu lanes with held sticks",
          "[game][menu][multiplayer]") {
    Input input;
    const std::array axes{PadAxis::LeftY, PadAxis::LeftX, PadAxis::LeftY, PadAxis::LeftX};
    const std::array directions{-0.8f, 0.8f, 0.8f, -0.8f};
    std::array<PadSnapshot, axes.size()> pads;
    for (s32 player = 0; player < static_cast<s32>(pads.size()); ++player) {
        auto& pad = pads[static_cast<usize>(player)];
        pad.connected = true;
        pad.axes[static_cast<usize>(axes[static_cast<usize>(player)])] =
            directions[static_cast<usize>(player)];
        input.setPad(player, pad);
    }
    for (s32 player = 0; player < static_cast<s32>(pads.size()); ++player) {
        const auto menu = readMenuInput(input, {}, MenuInputSource::forPlayer(player));
        CHECK(menu.up == (player == 0));
        CHECK(menu.right == (player == 1));
        CHECK(menu.down == (player == 2));
        CHECK(menu.left == (player == 3));
    }
    input.beginPoll();
    for (s32 player = 0; player < static_cast<s32>(pads.size()); ++player) {
        const auto menu = readMenuInput(input, {}, MenuInputSource::forPlayer(player));
        CHECK_FALSE(menu.any());
        CHECK(menu.upHeld == (player == 0));
        CHECK(menu.rightHeld == (player == 1));
        CHECK(menu.downHeld == (player == 2));
        CHECK(menu.leftHeld == (player == 3));
    }
    // A disconnected pad cannot continue steering; the remaining slots stay assigned.
    input.setPad(1, {});
    CHECK_FALSE(readMenuInput(input, {}, MenuInputSource::forPlayer(1)).rightHeld);
    CHECK(readMenuInput(input, {}, MenuInputSource::forPlayer(3)).leftHeld);
    input.beginPoll();
    input.setPad(1, pads[1]);
    CHECK(readMenuInput(input, {}, MenuInputSource::forPlayer(1)).right);
    CHECK_FALSE(readMenuInput(input, {}, MenuInputSource::forPlayer(3)).left);
    MenuBindings rebound;
    rebound.padRight = {PadButton::DpadRight};
    CHECK_FALSE(readMenuInput(input, rebound, MenuInputSource::forPlayer(1)).right);
}

TEST_CASE("the escape binding is read from the keyboard alone, typing or not", "[game][menu]") {
    Input input;
    input.beginPoll();
    input.setKey(Key::Escape, true);
    REQUIRE(readMenuInput(input, MenuBindings{}).escape);
    REQUIRE(readMenuInput(input, MenuBindings{}, MenuInputSource{}.typing()).escape);
    REQUIRE_FALSE(readMenuInput(input, MenuBindings{}, MenuInputSource::forPlayer(1)).escape);
    MenuBindings bindings;
    bindings.escape = {Key::Q};
    REQUIRE_FALSE(readMenuInput(input, bindings).escape);
    input.beginPoll();
    input.setKey(Key::Escape, false);
    REQUIRE_FALSE(readMenuInput(input, MenuBindings{}).escape);
}

TEST_CASE("a text field takes the typing keys away from the menu", "[game][menu]") {
    Input input;
    input.beginPoll();
    input.setKey(Key::W, true);
    input.setKey(Key::Space, true);
    input.setKey(Key::Backspace, true);
    input.addTypedChar('w');
    input.addTypedChar(' ');
    input.addTypedChar(0x20AC); // outside ASCII: dropped
    MenuInput menu = readMenuInput(input, MenuBindings{});
    REQUIRE(menu.up);
    REQUIRE(menu.select);
    REQUIRE(menu.back);
    REQUIRE(menu.typed.empty());
    REQUIRE_FALSE(menu.erase);

    menu = readMenuInput(input, MenuBindings{}, MenuInputSource{}.typing());
    REQUIRE_FALSE(menu.up);
    REQUIRE_FALSE(menu.upHeld);
    REQUIRE_FALSE(menu.select);
    REQUIRE_FALSE(menu.back);
    REQUIRE(menu.typed == "w ");
    REQUIRE(menu.erase);

    // Arrows and Enter still steer while typing.
    input.beginPoll();
    input.setKey(Key::W, false);
    input.setKey(Key::Space, false);
    input.setKey(Key::Backspace, false);
    input.setKey(Key::Up, true);
    input.setKey(Key::Enter, true);
    menu = readMenuInput(input, MenuBindings{}, MenuInputSource::forPlayer(0).typing());
    REQUIRE(menu.up);
    REQUIRE(menu.select);
    REQUIRE(menu.typed.empty());
    REQUIRE_FALSE(menu.erase);

    // Without the keyboard nothing is typed.
    input.addTypedChar('x');
    menu = readMenuInput(input, MenuBindings{}, MenuInputSource::forPlayer(1).typing());
    REQUIRE(menu.typed.empty());
}

} // namespace
