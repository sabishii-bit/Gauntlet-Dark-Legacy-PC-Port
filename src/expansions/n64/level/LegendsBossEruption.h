#pragma once

#include <optional>
#include <span>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/n64/level/LegendsDebrisStrategy.h"
#include "expansions/shared/formats/LegendsMap.h"

namespace gdl::game {

class LegendsBossEruption {
public:
    static constexpr f64 kLifetime = LegendsDebrisStrategy::kLifetime;
    static constexpr usize kMaximumFragments = 128;
    LegendsBossEruption() = default;
    explicit LegendsBossEruption(std::span<const formats::LegendsMapObject> objects);
    bool begin();
    void capturePresentation();
    void update(f32 seconds);
    std::optional<bool> visible(usize object) const;
    Mat4 transform(usize object, f32 alpha = -1) const;
    Vec3 offset(usize object, f32 alpha = -1) const;
    usize size() const { return m_fragments.size(); }

private:
    friend class LegendsAdapterMemento;
    struct Fragment {
        usize object = 0;
        LegendsDebrisStrategy trajectory;
    };
    const Fragment* find(usize object) const;
    std::vector<Fragment> m_fragments;
    f64 m_age = 0;
    f64 m_previousAge = 0;
    bool m_started = false;
};

}
