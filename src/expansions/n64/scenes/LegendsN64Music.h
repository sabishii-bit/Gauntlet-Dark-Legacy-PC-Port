#pragma once

#include <optional>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl {

/** The Tower's song while it plays its ending: game.bin e0044a18 starts 0x201c in place of
 * the Tower's own when the party arrives from Skorne's fall in the Underworld (e0045d34 at
 * 10), and PlaySong (e000cf28) keeps the token's low ten bits. */
inline constexpr u16 kLegendsN64EndingSong = 0x201c & 0x3ff;

/** Native US Legends level-table routing; null means no authored soundtrack. */
std::optional<u16> legendsN64SongForLevel(std::string_view directoryName);

} // namespace gdl
