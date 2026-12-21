#pragma once

#include <optional>
#include <span>
#include <string>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "expansions/dreamcast/level/LegendsDreamcastPortals.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "formats/WorldFile.h"

namespace gdl::game {

struct LegendsSecretEntry {
    std::string map;
    u8 player = 0;
    Vec3 position{0};
    f32 yaw = 0;
    bool operator==(const LegendsSecretEntry&) const = default;
};

class LegendsDreamcastSecretIconAdapter {
public:
    static constexpr s32 kType = 9;
    static constexpr s32 kSubtype = 50;
    static constexpr f32 kReach = 3;

    static std::optional<LegendsDreamcastSecretIconAdapter>
    of(const formats::ItemInfoRecord& info, const formats::ItemInstanceRecord& instance,
       u32 nativeIndex, usize figure, const LegendsDreamcastPortalPolicy& policy);

    std::optional<u8> touch(std::span<const LegendsPortalVisitor> visitors);
    bool used() const { return m_used; }
    const std::string& map() const { return m_map; }
    const Vec3& position() const { return m_position; }
    usize figure() const { return m_figure; }
    u32 nativeIndex() const { return m_nativeIndex; }

private:
    std::string m_map;
    Vec3 m_position{0};
    f32 m_radius = 0;
    usize m_figure = 0;
    u32 m_nativeIndex = 0;
    bool m_used = false;
};

} // namespace gdl::game
