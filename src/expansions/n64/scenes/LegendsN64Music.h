#pragma once

#include <optional>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl {

/** The Tower's song while it plays its ending: game.bin e0044a18 starts 0x201c in place of
 * the Tower's own when the party arrives from Skorne's fall in the Underworld (e0045d34 at
 * 10), and PlaySong (e000cf28) keeps the token's low ten bits. */
inline constexpr u16 kLegendsN64EndingSong = 0x201c & 0x3ff;

/** The main menu's song, LOOPING_TITS: game.bin e0043970, the game-main state machine's
 * (FUN_e0042614) main menu state 8, sub-state 1, plays token 0x2010, and PlaySong keeps its
 * low ten bits. */
inline constexpr u16 kLegendsN64MenuSong = 0x2010 & 0x3ff;

/** Native US Legends level-table routing; null means no authored soundtrack. */
std::optional<u16> legendsN64SongForLevel(std::string_view directoryName);

} // namespace gdl
