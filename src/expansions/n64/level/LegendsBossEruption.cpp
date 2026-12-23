#include "expansions/n64/level/LegendsBossEruption.h"

#include <algorithm>
#include <cmath>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/math/Mt19937.h"

namespace gdl::game {

LegendsBossEruption::LegendsBossEruption(std::span<const formats::LegendsMapObject> objects) {
    Mt19937 random{0x534b4f31U};
    for (usize index = 0; index < objects.size(); ++index) {
        const auto& object = objects[index];
        if ((object.flags & 0x200U) == 0 || !object.name.starts_with("ROCKFLY")) {
            continue;
        }
        if (m_fragments.size() == kMaximumFragments) {
            throw FormatError("N64 boss entrance: excessive fragment roster");
        }
        m_fragments.push_back(
            {index, LegendsDebrisStrategy{Vec3{object.transform[3]},
                                          LegendsDebrisStrategy::Motion::Erupt, random}});
    }
}

bool LegendsBossEruption::begin() {
    if (m_started || m_fragments.empty()) {
        return false;
    }
    m_started = true;
    m_age = m_previousAge = 0;
    return true;
}

void LegendsBossEruption::capturePresentation() {
    m_previousAge = m_age;
}

void LegendsBossEruption::update(f32 seconds) {
    if (m_started && std::isfinite(seconds) && seconds > 0) {
        m_age = std::min(kLifetime, m_age + static_cast<f64>(seconds));
    }
}

const LegendsBossEruption::Fragment* LegendsBossEruption::find(usize object) const {
    const auto found = std::ranges::find(m_fragments, object, &Fragment::object);
    return found == m_fragments.end() ? nullptr : &*found;
}

std::optional<bool> LegendsBossEruption::visible(usize object) const {
    return find(object) ? std::optional{!m_started || m_age < kLifetime} : std::nullopt;
}

Mat4 LegendsBossEruption::transform(usize object, f32 alpha) const {
    const auto* fragment = find(object);
    return fragment && m_started ? fragment->trajectory.transform(m_age, m_previousAge, alpha)
                                 : Mat4{1};
}

Vec3 LegendsBossEruption::offset(usize object, f32 alpha) const {
    const auto* fragment = find(object);
    return fragment && m_started
               ? Vec3{0, fragment->trajectory.sample(m_age, m_previousAge, alpha).height, 0}
               : Vec3{0};
}

}
