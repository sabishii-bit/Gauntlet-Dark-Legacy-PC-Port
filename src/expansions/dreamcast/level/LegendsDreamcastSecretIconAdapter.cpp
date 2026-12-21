#include "expansions/dreamcast/level/LegendsDreamcastSecretIconAdapter.h"

#include <cmath>

namespace gdl::game {
namespace {
bool finite(const Vec3& point) {
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
}
} // namespace

std::optional<LegendsDreamcastSecretIconAdapter>
LegendsDreamcastSecretIconAdapter::of(const formats::ItemInfoRecord& info,
                                      const formats::ItemInstanceRecord& instance, u32 nativeIndex,
                                      usize figure, const LegendsDreamcastPortalPolicy& policy) {
    if (info.type != kType || info.subtype != kSubtype || instance.params[0] != 0 ||
        instance.params[1] != 0 || instance.params[2] != 0 || instance.params[3] != 0 ||
        !finite(instance.position) || !std::isfinite(info.radius) || info.radius <= 0) {
        return std::nullopt;
    }
    const u8 letter = instance.params[4];
    const u8 number = instance.params[5];
    if ((letter != 'S' && letter != 's') || number < '1' || number > '9') {
        return std::nullopt;
    }
    std::string map = "levels";
    map += static_cast<char>(number);
    const auto* stage = policy.find(map);
    if (stage == nullptr || !stage->coinSeconds) {
        return std::nullopt;
    }
    LegendsDreamcastSecretIconAdapter icon;
    icon.m_map = std::move(map);
    icon.m_position = instance.position;
    icon.m_radius = info.radius;
    icon.m_figure = figure;
    icon.m_nativeIndex = nativeIndex;
    return icon;
}

std::optional<u8>
LegendsDreamcastSecretIconAdapter::touch(std::span<const LegendsPortalVisitor> visitors) {
    if (m_used) {
        return std::nullopt;
    }
    std::optional<u8> toucher;
    for (const auto& visitor : visitors) {
        if (!visitor.alive || visitor.player >= LegendsPortalVisitor::kSeats ||
            !finite(visitor.position) || !std::isfinite(visitor.radius) || visitor.radius < 0) {
            continue;
        }
        const Vec3 away = visitor.position - m_position;
        const f32 reach = m_radius + visitor.radius;
        if (std::abs(away.y) <= LegendsDreamcastPortal::kReach &&
            away.x * away.x + away.z * away.z <= reach * reach &&
            (!toucher || visitor.player < *toucher)) {
            toucher = visitor.player;
        }
    }
    m_used = toucher.has_value();
    return toucher;
}

} // namespace gdl::game
