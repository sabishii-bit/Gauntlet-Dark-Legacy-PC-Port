#pragma once

#include <array>

#include "engine/core/Types.h"

#include "game/characters/LevelResults.h"

namespace gdl::game {

/** One figure of a tally as the Legends games count it. */
struct LegendsTallyLine {
    bool started = false; ///< its count has begun, and so it shows
    f32 fraction = 0;     ///< how far its count has come, 0 to 1
    /** The figure shown: the total times the fraction, rounded down, but from the frame it
     * begins never less than its first step nor more than the total. */
    s32 counted = 0;
};

/** The three figures of a tally, in LevelResults' order: gold, kills, experience. */
using LegendsTallyLines = std::array<LegendsTallyLine, 3>;

/** How far Dark Legacy's tally has come, 0 to 1: the rows its piles have grown over all they
 * will grow, which climb one a tick whatever pile is growing; 1 once it is finished. */
f32 legendsTallyProgress(const LevelTally& tally);

/**
 * Dark Legacy's tally told the way both Legends games count theirs: gold, then kills, then
 * experience, one after another, each for its `weights` share of the whole, within the time
 * Dark Legacy's own piles take. The count ends on the step Dark Legacy's does, so its sounds,
 * presses and timing stay its own; only which figure is seen counting changes. A count with no
 * weight passes in an instant; with no weight at all they share the time equally. A count's
 * `firsts` is what it adds before it is first drawn, so that is the least it shows once begun.
 */
LegendsTallyLines legendsTallyLines(const LevelTally& tally, const std::array<f32, 3>& weights,
                                    const std::array<s32, 3>& firsts = {});

/** The figure counting now: the last begun. */
usize legendsTallyRunning(const LegendsTallyLines& lines);

} // namespace gdl::game
