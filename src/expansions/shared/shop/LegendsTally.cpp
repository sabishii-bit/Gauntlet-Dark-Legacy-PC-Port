#include "expansions/shared/shop/LegendsTally.h"

#include <algorithm>
#include <cmath>

namespace gdl::game {

f32 legendsTallyProgress(const LevelTally& tally) {
    if (tally.finished()) {
        return 1.0f;
    }
    f32 grown = 0;
    f32 whole = 0;
    for (usize pile = 0; pile < 3; ++pile) {
        grown += tally.height(pile) - LevelTally::kInitialHeight;
        whole += tally.targetHeight(pile) - LevelTally::kInitialHeight;
    }
    return whole > 0 ? std::clamp(grown / whole, 0.0f, 1.0f) : 1.0f;
}

LegendsTallyLines legendsTallyLines(const LevelTally& tally, const std::array<f32, 3>& weights,
                                    const std::array<s32, 3>& firsts) {
    std::array<f32, 3> shares{};
    f32 whole = 0;
    for (usize line = 0; line < shares.size(); ++line) {
        shares[line] = std::max(weights[line], 0.0f);
        whole += shares[line];
    }
    if (!(whole > 0)) {
        shares.fill(1.0f);
        whole = 3.0f;
    }
    const f32 progress = legendsTallyProgress(tally) * whole;
    LegendsTallyLines lines;
    f32 before = 0;
    for (usize line = 0; line < lines.size(); ++line) {
        const f32 share = shares[line];
        LegendsTallyLine& shown = lines[line];
        // Each count begins where the one before it ends; the first from the start.
        shown.started = line == 0 || progress >= before;
        shown.fraction = tally.finished() ? 1.0f
                         : share > 0      ? std::clamp((progress - before) / share, 0.0f, 1.0f)
                                          : (progress >= before ? 1.0f : 0.0f);
        const s32 total = std::max(tally.results().totals[line], 0);
        shown.counted = static_cast<s32>(std::floor(static_cast<f32>(total) * shown.fraction));
        if (shown.started) {
            shown.counted = std::min(std::max(shown.counted, firsts[line]), total);
        }
        before += share;
    }
    return lines;
}

usize legendsTallyRunning(const LegendsTallyLines& lines) {
    usize running = 0;
    for (usize line = 0; line < lines.size(); ++line) {
        if (lines[line].started) {
            running = line;
        }
    }
    return running;
}

} // namespace gdl::game
