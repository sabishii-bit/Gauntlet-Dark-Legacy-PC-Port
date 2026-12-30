#include "game/addons/play/PlayTicksAdapter.h"

#include <cmath>
#include <utility>

#include "engine/addons/package/PackageLimits.h"

namespace gdl::game {

namespace {

constexpr u64 kPartsOfASecond = PackageLimits::kDecimalScale;

} // namespace

u64 PlayTicksAdapter::fromTenThousandths(s64 tenThousandthsOfASecond, u32 tickRate) noexcept {
    if (tenThousandthsOfASecond <= 0) {
        return 0;
    }
    const auto parts = static_cast<u64>(tenThousandthsOfASecond);
    const u64 wholeSeconds = parts / kPartsOfASecond;
    const u64 restOfASecond = parts % kPartsOfASecond;
    return wholeSeconds * tickRate +
           (restOfASecond * tickRate + kPartsOfASecond - 1) / kPartsOfASecond;
}

void PlayTicksAdapter::takeReading(f32 playSeconds) noexcept {
    const f32 earlier = std::exchange(m_reading, playSeconds);
    if (playSeconds > earlier) {
        const f64 passed = static_cast<f64>(playSeconds) - static_cast<f64>(earlier);
        m_ticks += static_cast<u64>(std::llround(passed * m_tickRate));
    }
}

} // namespace gdl::game
