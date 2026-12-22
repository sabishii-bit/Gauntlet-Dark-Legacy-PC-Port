#include "game/party/ArrivalState.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "engine/math/PortableMath.h"

#include "game/party/BodyCollision.h"
#include "game/party/PlayerRuntime.h"
#include "game/players/PowerupEffects.h"

namespace gdl::game {
namespace {
bool overlaps(const PlayerRuntime& self, const PlayerRuntime& other) {
    if (other.departed || other.life != PlayerLife::Standing) {
        return false;
    }
    const Vec3 gap = other.actor.position() - self.actor.position();
    const f32 rise = gap.y + BodyCollision::contactHeight(other.actor) -
                     BodyCollision::contactHeight(self.actor);
    return std::abs(rise) <= self.actor.height() * 0.5f &&
           portable::hypot(gap.x, gap.z) <= self.actor.reach() + other.actor.reach();
}
}

void ArrivalState::begin(s32 anchor, const PlayerRuntime& player,
                         std::span<const PlayerRuntime> party) {
    m_anchor = anchor;
    m_pass = 0;
    m_ticks = 0;
    for (const auto& other : party) {
        const s32 seat = other.actor.player();
        if (seat >= 0 && seat < kSeats && seat != player.actor.player() &&
            (seat == anchor || overlaps(player, other))) {
            m_pass |= 1u << seat;
        }
    }
}

void ArrivalState::advance(s32 ticks, const PlayerRuntime& player,
                           std::span<const PlayerRuntime> party) {
    if (!active()) {
        return;
    }
    const auto anchor = std::ranges::find_if(
        party, [this](const PlayerRuntime& other) { return other.actor.player() == m_anchor; });
    if (player.departed || player.life != PlayerLife::Standing || anchor == party.end() ||
        !overlaps(player, *anchor)) {
        *this = {};
        return;
    }
    m_ticks += static_cast<u32>(ticks);
}

f32 ArrivalState::alpha() const {
    constexpr f32 kPeriod = 60.0f;
    const f32 phase = static_cast<f32>(m_ticks % 60) / kPeriod;
    return PowerupEffects::kInvisibleAlpha -
           PowerupEffects::kInvisibleWaver * portable::sin(2.0f * std::numbers::pi_v<f32> * phase);
}
}
