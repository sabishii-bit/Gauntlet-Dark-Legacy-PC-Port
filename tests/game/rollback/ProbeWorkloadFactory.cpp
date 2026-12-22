#include "game/rollback/ProbeWorkloadFactory.h"

#include <array>
#include <cmath>
#include <stdexcept>

#include "engine/math/Math.h"

#include "game/rollback/ProbeOptionsBuilder.h"

namespace gdl::test {
using namespace game;

ProbeWorkloadFactory::ProbeWorkloadFactory(const ProbeOptions& options)
    : m_players(options.players), m_perturbTick(options.perturbTick),
      m_combat(options.workload == "combat"), m_mouse(options.aim == "mouse") {
    if (m_players == 0 || m_players > InputCommand::kSeats) {
        throw std::invalid_argument("Invalid player count");
    }
}

SessionInputs::Frame ProbeWorkloadFactory::frame(u32 tick) const {
    constexpr std::array<Vec2, 4> kDirections{Vec2{0, 1}, Vec2{1, 0}, Vec2{0, -1}, Vec2{-1, 0}};
    SessionInputs::Frame inputs;
    for (u32 seat = 0; seat < m_players; ++seat) {
        auto& input = inputs[seat];
        if (m_combat && tick > 360) {
            const u32 elapsed = tick - 361;
            const u32 phase = (elapsed + seat * 30) % 240;
            const Vec2 direction = kDirections[(elapsed / 120 + seat) % kDirections.size()];
            input.move = {direction, 1};
            input.aimDirection = Vec3{direction.x, 0, -direction.y};
            input.attack = phase < 90;
            input.attackPressed = phase == 0;
            input.strongAttack = phase >= 120 && phase < 150;
            input.turbo = phase >= 180 && phase < 190;
            input.defendPressed = phase == 180;
            input.usePotion = elapsed % 600 == 300;
            input.menu.select = elapsed % 120 == 0;
            input.menu.buttonPressed = input.menu.select;
        }
        if (m_mouse) {
            const auto angle = glm::radians(static_cast<f32>(2 * (tick % 180) + seat * 90) +
                                            (tick % 2 != 0 ? 0.15f : -0.15f));
            input.aimDirection = Vec3{std::sin(angle), 0, -std::cos(angle)};
            input.freeMove = true;
        }
        if (seat == 0 && tick == m_perturbTick) {
            input.move = {{-1, 0}, 1};
            input.aimDirection = Vec3{-1, 0, 0};
            input.usePotion = true;
        }
    }
    return inputs;
}

std::vector<InputCommand> ProbeWorkloadFactory::journal(u32 tick) const {
    const auto inputs = frame(tick);
    std::vector<InputCommand> commands;
    commands.reserve(m_players);
    for (u32 seat = 0; seat < m_players; ++seat) {
        commands.push_back(SessionInputs::command(inputs[seat], 1, tick, 1, static_cast<u8>(seat)));
    }
    return commands;
}
}
