#include <array>
#include <functional>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/party/PlayInput.h"

namespace {

using namespace gdl;
using gdl::game::buttonsUp;
using gdl::game::PlayInput;

TEST_CASE("every button held or pressed, and every menu press, keeps a frame's buttons down",
          "[game][party][play-input]") {
    using Press = std::function<void(PlayInput&)>;
    const std::array<Press, 21> presses{
        [](PlayInput& in) { in.attack = true; },
        [](PlayInput& in) { in.usePotion = true; },
        [](PlayInput& in) { in.throwPotion = true; },
        [](PlayInput& in) { in.shieldPotion = true; },
        [](PlayInput& in) { in.strafe = true; },
        [](PlayInput& in) { in.strongAttack = true; },
        [](PlayInput& in) { in.turbo = true; },
        [](PlayInput& in) { in.combo = true; },
        [](PlayInput& in) { in.defendPressed = true; },
        [](PlayInput& in) { in.chargePressed = true; },
        [](PlayInput& in) { in.attackPressed = true; },
        [](PlayInput& in) { in.turboAttackPressed = true; },
        [](PlayInput& in) { in.selector.up = true; },
        [](PlayInput& in) { in.selector.right = true; },
        [](PlayInput& in) { in.hintTopic = 2; },
        [](PlayInput& in) { in.menu.select = true; },
        [](PlayInput& in) { in.menu.back = true; },
        [](PlayInput& in) { in.menu.start = true; },
        [](PlayInput& in) { in.menu.escape = true; },
        [](PlayInput& in) { in.menu.pointerPressed = true; },
        [](PlayInput& in) { in.menu.pointerBack = true; },
    };
    for (usize press = 0; press < presses.size(); ++press) {
        CAPTURE(press);
        PlayInput input;
        presses[press](input);
        CHECK_FALSE(buttonsUp(input));
    }
}

TEST_CASE("movement, aim and a held direction are not buttons", "[game][party][play-input]") {
    PlayInput input;
    CHECK(buttonsUp(input));
    input.move = {{0.6f, -0.8f}, 1};
    input.aimDirection = Vec3{1, 0, 0};
    input.consoleFlight = Vec3{0, 1, 0};
    input.freeMove = true;
    input.menu.upHeld = true;
    input.menu.leftHeld = true;
    // A held mouse button acts in play only through a play binding (attack, strong attack); the
    // menus' drag alone is not one, and every player's reading sees the shared mouse.
    input.menu.pointer = Vec2{0.5f, 0.5f};
    input.menu.pointerHeld = true;
    CHECK(buttonsUp(input));
}

} // namespace
