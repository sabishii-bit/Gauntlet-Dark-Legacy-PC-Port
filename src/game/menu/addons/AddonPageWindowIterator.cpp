#include "game/menu/addons/AddonPageWindowIterator.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageLayout.h"

namespace gdl::game {

void AddonPageWindowIterator::take(std::span<const AddonPageRow> rows, usize inView) {
    const std::string firstInView = m_addons.empty() ? std::string{} : m_addons.at(m_first);
    m_addons.clear();
    m_addons.reserve(rows.size());
    for (const AddonPageRow& row : rows) {
        m_addons.push_back(row.addon);
    }
    m_inView = inView;
    if (const auto kept = std::ranges::find(m_addons, firstInView); kept != m_addons.end()) {
        m_first = static_cast<usize>(std::ranges::distance(m_addons.begin(), kept));
    }
    m_first = std::min(m_first, lastFirst());
}

bool AddonPageWindowIterator::step(s32 rows) {
    return moveTo(static_cast<s64>(m_first) + rows);
}

bool AddonPageWindowIterator::dragTo(f32 y) {
    const std::optional<AddonPageBar> held = bar();
    if (!held.has_value()) {
        return false;
    }
    const f32 travel = held->track.height - held->thumb.height;
    const f32 share = (y - held->track.y - held->thumb.height / 2.0f) / travel;
    return moveTo(std::llround(std::clamp(share, 0.0f, 1.0f) * static_cast<f32>(lastFirst())));
}

usize AddonPageWindowIterator::shown() const noexcept {
    return std::min(m_inView, m_addons.size() - m_first);
}

std::optional<AddonPageBar> AddonPageWindowIterator::bar() const {
    if (lastFirst() == 0) {
        return std::nullopt;
    }
    const Rect& track = AddonPageLayout::kBarTrackArea;
    const f32 share = static_cast<f32>(m_inView) / static_cast<f32>(m_addons.size());
    Rect thumb = track;
    thumb.height = std::max(AddonPageLayout::kShortestThumb, track.height * share);
    thumb.y +=
        (track.height - thumb.height) * static_cast<f32>(m_first) / static_cast<f32>(lastFirst());
    return AddonPageBar{.track = track, .thumb = thumb, .click = AddonPageLayout::kBarClickArea};
}

usize AddonPageWindowIterator::lastFirst() const noexcept {
    const usize held = std::max<usize>(m_inView, 1);
    return m_addons.size() > held ? m_addons.size() - held : 0;
}

bool AddonPageWindowIterator::moveTo(s64 first) noexcept {
    const s64 inside = std::clamp<s64>(first, 0, static_cast<s64>(lastFirst()));
    const auto next = static_cast<usize>(inside);
    return std::exchange(m_first, next) != next;
}

} // namespace gdl::game
